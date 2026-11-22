/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <json/json.h>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

struct Param {
    std::string name;
    double coef;
    double scale;
    double mean;
};

struct YParam {
    double scale;
    double mean;
    double intercept;
};

class Predictor {
  public:
    explicit Predictor(std::string name);
    ~Predictor();

    int predict(std::map<std::string, int>* temps);
    const std::string& get_name() const { return mName; }
    void add_param(Param* param) { mParams.push_back(param); }
    void set_y_param(YParam* y) { mY = y; }

  private:
    std::string mName;
    std::vector<Param*> mParams;
    YParam* mY;
};

struct HeatSource {
    int r1;
    int c1;
    int r2;
    int c2;
};

struct Param2D {
    std::vector<double> coef;
    double mean;
    double scale;
};

class Predictor2D {
  public:
    Predictor2D(int width, int height);
    ~Predictor2D();

    void add_heat_source(int surface, std::string name, HeatSource* hs);
    void add_param(int surface, const std::string& name, Param2D* param);
    void clear(int surface);

    double** predict(std::map<std::string, int>* temps);
    double** predict_heat_sources(std::map<std::string, int>* temps);
    double** predict_all(std::map<std::string, int>* temps);
    void average_heat_sources(double** grids, std::map<std::string, int>* temps);

    void set_mode(int mode) { mMode = mode; }
    int get_width() const { return mWidth; }
    int get_height() const { return mHeight; }

  private:
    int mMode;
    int mWidth;
    int mHeight;
    std::map<std::string, Param2D*> mParams[2];
    double* mGrid[2];
    std::map<std::string, HeatSource*> mHeatSources[2];
    std::set<int> mActiveIndices[2];
};

class Lrps {
  public:
    explicit Lrps(std::string jsonPath);
    ~Lrps();

    int init_from_json(const std::string& jsonPath);
    int get_temperatures(std::map<std::string, int>* temps);
    double** get_heatmap(std::map<std::string, int>* temps);

    bool has_predictors() const { return !mPredictors.empty(); }
    bool has_heatmap() const { return mPredictor2D != nullptr; }

  private:
    std::vector<Predictor*> mPredictors;
    Predictor2D* mPredictor2D;
};

Predictor* parse_lrp(std::string name, const Json::Value& root);
Predictor2D* parse_2d_lrp(const Json::Value& root);

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
