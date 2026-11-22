/*
 * Copyright (C) The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "Samsung-Thermal"

#include "Predictor.h"

#include <fstream>
#include <memory>
#include <sys/stat.h>

#include <log/log.h>

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

namespace {
constexpr int kInvalidTemp = -999;
constexpr int kInvalidThreshold = -300;
const char* const kSurfaceNames[2] = {"front", "rear"};
const char kSurfaceSuffix[2] = {'F', 'R'};
}  // namespace

Predictor::Predictor(std::string name) : mName(std::move(name)), mY(nullptr) {}

Predictor::~Predictor() {
    delete mY;
    for (Param* p : mParams) {
        delete p;
    }
    mParams.clear();
}

int Predictor::predict(std::map<std::string, int>* temps) {
    if (mY == nullptr) {
        (*temps)[mName] = kInvalidTemp;
        return kInvalidTemp;
    }

    double sum = 0.0;
    for (Param* p : mParams) {
        auto it = temps->find(p->name);
        if (it == temps->end()) {
            (*temps)[mName] = kInvalidTemp;
            return kInvalidTemp;
        }
        int val = it->second;
        if (val < kInvalidThreshold) {
            (*temps)[mName] = val;
            return val;
        }
        sum += p->coef * ((static_cast<double>(val) - p->mean) / p->scale);
    }

    int predicted = static_cast<int>(((sum + mY->intercept) * mY->scale + mY->mean) * 10.0);
    (*temps)[mName] = predicted;
    return predicted;
}

Predictor2D::Predictor2D(int width, int height) : mMode(0), mWidth(width), mHeight(height) {
    const int total = width * height;
    mGrid[0] = new double[total]();
    mGrid[1] = new double[total]();
}

Predictor2D::~Predictor2D() {
    for (int s = 0; s < 2; ++s) {
        clear(s);
        delete[] mGrid[s];
        mGrid[s] = nullptr;
        for (auto& kv : mHeatSources[s]) {
            delete kv.second;
        }
        mHeatSources[s].clear();
        mActiveIndices[s].clear();
    }
}

void Predictor2D::add_heat_source(int surface, std::string name, HeatSource* hs) {
    mHeatSources[surface][std::move(name)] = hs;
    for (int r = hs->r1; r < hs->r2; ++r) {
        for (int c = hs->c1; c < hs->c2; ++c) {
            int idx = r * mWidth + c;
            if (idx >= 0 && idx < mWidth * mHeight) {
                mActiveIndices[surface].insert(idx);
            }
        }
    }
}

void Predictor2D::add_param(int surface, const std::string& name, Param2D* param) {
    mParams[surface][name] = param;
}

void Predictor2D::clear(int surface) {
    for (auto& kv : mParams[surface]) {
        delete kv.second;
    }
    mParams[surface].clear();
}

double** Predictor2D::predict_heat_sources(std::map<std::string, int>* temps) {
    for (int s = 0; s < 2; ++s) {
        mGrid[s][0] = 0.0;
        for (int idx : mActiveIndices[s]) {
            mGrid[s][idx] = 0.0;
        }

        Param2D* intercept = nullptr;
        bool valid = true;
        for (const auto& kv : mParams[s]) {
            const std::string& feature = kv.first;
            Param2D* param = kv.second;
            if (feature == "intercept") {
                intercept = param;
                continue;
            }
            auto it = temps->find(feature);
            if (it == temps->end()) {
                mGrid[s][0] = static_cast<double>(kInvalidTemp);
                valid = false;
                break;
            }
            int val = it->second;
            if (val < kInvalidThreshold) {
                mGrid[s][0] = static_cast<double>(val);
                valid = false;
                break;
            }
            double normalized = (static_cast<double>(val) - param->mean) / param->scale;
            for (int idx : mActiveIndices[s]) {
                if (static_cast<size_t>(idx) < param->coef.size()) {
                    mGrid[s][idx] += normalized * param->coef[idx];
                }
            }
        }

        if (valid && intercept != nullptr) {
            for (int idx : mActiveIndices[s]) {
                if (static_cast<size_t>(idx) < intercept->coef.size()) {
                    mGrid[s][idx] = mGrid[s][idx] * intercept->scale + intercept->mean +
                                    intercept->coef[idx];
                }
            }
        }
    }
    return mGrid;
}

double** Predictor2D::predict_all(std::map<std::string, int>* temps) {
    const int total = mWidth * mHeight;
    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < total; ++i) {
            mGrid[s][i] = 0.0;
        }

        Param2D* intercept = nullptr;
        bool valid = true;
        for (const auto& kv : mParams[s]) {
            const std::string& feature = kv.first;
            Param2D* param = kv.second;
            if (feature == "intercept") {
                intercept = param;
                continue;
            }
            auto it = temps->find(feature);
            if (it == temps->end()) {
                mGrid[s][0] = static_cast<double>(kInvalidTemp);
                valid = false;
                break;
            }
            int val = it->second;
            if (val < kInvalidThreshold) {
                mGrid[s][0] = static_cast<double>(val);
                valid = false;
                break;
            }
            double normalized = (static_cast<double>(val) - param->mean) / param->scale;
            for (int i = 0; i < total && static_cast<size_t>(i) < param->coef.size(); ++i) {
                mGrid[s][i] += normalized * param->coef[i];
            }
        }

        if (valid && total > 0 && intercept != nullptr) {
            for (int i = 0; i < total && static_cast<size_t>(i) < intercept->coef.size(); ++i) {
                mGrid[s][i] =
                        mGrid[s][i] * intercept->scale + intercept->mean + intercept->coef[i];
            }
        }
    }
    return mGrid;
}

void Predictor2D::average_heat_sources(double** grids, std::map<std::string, int>* temps) {
    for (int s = 0; s < 2; ++s) {
        for (const auto& kv : mHeatSources[s]) {
            const std::string& hsName = kv.first;
            const HeatSource* hs = kv.second;
            std::string key = hsName + "2_";
            key.push_back(kSurfaceSuffix[s]);

            double val = grids[s][0];
            if (val >= static_cast<double>(kInvalidThreshold)) {
                double sum = 0.0;
                for (int r = hs->r1; r < hs->r2; ++r) {
                    for (int c = hs->c1; c < hs->c2; ++c) {
                        int idx = r * mWidth + c;
                        if (idx >= 0 && idx < mWidth * mHeight) {
                            sum += grids[s][idx];
                        }
                    }
                }
                int count = (hs->c2 - hs->c1) * (hs->r2 - hs->r1);
                val = (count > 0) ? (sum / static_cast<double>(count))
                                  : static_cast<double>(kInvalidTemp);
            }
            (*temps)[key] = static_cast<int>(val);
        }
    }
}

double** Predictor2D::predict(std::map<std::string, int>* temps) {
    if (mMode == 0) {
        predict_heat_sources(temps);
    } else {
        predict_all(temps);
    }
    average_heat_sources(mGrid, temps);

    const std::string prefixes[5] = {"AP2_", "CHG2_", "DC2_", "MEM2_", "WIFI2_"};
    int maxFront = kInvalidTemp;
    int maxRear = kInvalidTemp;
    for (const std::string& prefix : prefixes) {
        auto itF = temps->find(prefix + "F");
        if (itF != temps->end() && maxFront < itF->second) {
            maxFront = itF->second;
        }
        auto itR = temps->find(prefix + "R");
        if (itR != temps->end() && maxRear < itR->second) {
            maxRear = itR->second;
        }
    }

    int maxBoth = (maxFront > maxRear) ? maxFront : maxRear;
    (*temps)["LRF2"] = maxFront;
    (*temps)["LRB2"] = maxRear;
    (*temps)["LRP2"] = maxBoth;
    (*temps)["SKIN"] = maxBoth;
    return mGrid;
}

Predictor* parse_lrp(std::string name, const Json::Value& root) {
    auto* predictor = new Predictor(std::move(name));
    for (Json::ArrayIndex i = 0; i < root.size(); ++i) {
        const Json::Value& entry = root[i];
        std::string paramName = entry["name"].asString();
        double coef = entry["coef"].asDouble();
        double scale = entry["scale"].asDouble();
        double mean = entry["mean"].asDouble();
        ALOGD("%5s : %1.7lf | %3.7lf | %3.7lf", paramName.c_str(), coef, scale, mean);

        if (paramName == "Y") {
            if (scale == 0.0 || mean == 0.0) {
                delete predictor;
                return nullptr;
            }
            auto* y = new YParam();
            y->scale = scale;
            y->mean = mean;
            y->intercept = entry["intercept"].asDouble();
            predictor->set_y_param(y);
        } else {
            if (coef == 0.0 || scale == 0.0 || mean == 0.0) {
                delete predictor;
                return nullptr;
            }
            auto* p = new Param();
            p->name = std::move(paramName);
            p->coef = coef;
            p->scale = scale;
            p->mean = mean;
            predictor->add_param(p);
        }
    }
    return predictor;
}

Predictor2D* parse_2d_lrp(const Json::Value& root) {
    if (!root.isObject()) {
        return nullptr;
    }

    int width = root["width"].asInt();
    int height = root["height"].asInt();
    ALOGD("%d %d", width, height);
    if (width <= 0 || height <= 0) {
        return nullptr;
    }

    auto* predictor = new Predictor2D(width, height);
    for (int s = 0; s < 2; ++s) {
        ALOGD("- for %s", kSurfaceNames[s]);
        Json::Value surfaceObj = root[kSurfaceNames[s]];
        if (surfaceObj["heatsource"].isObject()) {
            const Json::Value& hsObj = surfaceObj["heatsource"];
            for (auto it = hsObj.begin(); it != hsObj.end(); ++it) {
                const Json::Value& rect = *it;
                if (rect.isArray() && rect.size() == 4) {
                    int r1 = rect[0].asInt();
                    int c1 = rect[1].asInt();
                    int r2 = rect[2].asInt();
                    int c2 = rect[3].asInt();
                    std::string hsName = it.key().asString();
                    ALOGD("%s -> (%d, %d, %d, %d)", hsName.c_str(), r1, c1, r2, c2);
                    predictor->add_heat_source(s, std::move(hsName),
                                               new HeatSource{r1, c1, r2, c2});
                }
            }
            surfaceObj.removeMember("heatsource");
        }

        for (auto it = surfaceObj.begin(); it != surfaceObj.end(); ++it) {
            const Json::Value& featObj = *it;
            if (!featObj.isObject()) {
                continue;
            }
            if (!featObj["coef"].isArray() || !featObj["mean"].isDouble() ||
                !featObj["scale"].isDouble()) {
                predictor->clear(s);
                delete predictor;
                return nullptr;
            }

            const Json::Value& coefArr = featObj["coef"];
            std::vector<double> coefs;
            coefs.reserve(coefArr.size());
            for (Json::ArrayIndex j = 0; j < coefArr.size(); ++j) {
                coefs.push_back(coefArr[j].asDouble());
            }
            double mean = featObj["mean"].asDouble();
            double scale = featObj["scale"].asDouble();
            std::string key = it.key().asString();
            ALOGD("%5s : %3d | %3.7lf | %1.7lf", key.c_str(), static_cast<int>(coefs.size()), mean,
                  scale);

            auto* p2d = new Param2D();
            p2d->coef = std::move(coefs);
            p2d->mean = mean;
            p2d->scale = scale;
            predictor->add_param(s, key, p2d);
        }
    }
    return predictor;
}

Lrps::Lrps(std::string jsonPath) : mPredictor2D(nullptr) {
    int res = init_from_json(jsonPath);
    if (res != 0) {
        ALOGW("init_from_json(%s) failed with code %d", jsonPath.c_str(), res);
    } else {
        ALOGI("init_from_json(%s) succeeded", jsonPath.c_str());
    }
}

Lrps::~Lrps() {
    for (Predictor* p : mPredictors) {
        delete p;
    }
    mPredictors.clear();
    delete mPredictor2D;
    mPredictor2D = nullptr;
}

int Lrps::init_from_json(const std::string& jsonPath) {
    struct stat st {};
    if (stat(jsonPath.c_str(), &st) != 0) {
        return 1;
    }

    std::ifstream ifs(jsonPath);
    if (!ifs.is_open()) {
        return 2;
    }

    Json::CharReaderBuilder builder;
    Json::Value root;
    std::string errs;
    if (!Json::parseFromStream(builder, ifs, &root, &errs)) {
        ALOGE("Failed to parse %s: %s", jsonPath.c_str(), errs.c_str());
        return 3;
    }

    for (auto it = root.begin(); it != root.end(); ++it) {
        std::string key = it.key().asString();
        ALOGD("## %s parameters ##", key.c_str());
        if (key == "heatmap") {
            mPredictor2D = parse_2d_lrp(*it);
            if (mPredictor2D != nullptr) {
                ALOGD("# predictor2d is available!");
            }
        } else {
            Predictor* p = parse_lrp(key, *it);
            if (p != nullptr) {
                mPredictors.push_back(p);
            }
        }
    }
    return 0;
}

int Lrps::get_temperatures(std::map<std::string, int>* temps) {
    int maxLr = kInvalidTemp;
    for (Predictor* p : mPredictors) {
        int val = p->predict(temps);
        if (p->get_name().find("LR") != std::string::npos) {
            if (val > maxLr) {
                maxLr = val;
            }
        }
    }

    if (temps->find("LRF") != temps->end()) {
        (*temps)["SKINF"] = (*temps)["LRF"];
    }
    if (temps->find("LRB") != temps->end()) {
        (*temps)["SKINB"] = (*temps)["LRB"];
    }
    (*temps)["LRP"] = maxLr;
    (*temps)["SKIN"] = maxLr;
    return maxLr;
}

double** Lrps::get_heatmap(std::map<std::string, int>* temps) {
    if (mPredictor2D == nullptr) {
        return nullptr;
    }
    return mPredictor2D->predict(temps);
}

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
