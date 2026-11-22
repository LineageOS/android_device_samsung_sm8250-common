/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ThermalCore.h"

#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "TemperatureProvider.h"

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

namespace {

constexpr int kNormalPollingPeriodMs = 10000;
constexpr int kValidTempFloor = -300;

std::mutex gSeverityMutex;
std::map<TemperatureType, ThrottlingSeverity> gSeverityMap;
std::map<CoolingType, std::vector<std::string>> gCoolingDevices;

const std::string gCpuCdevPath = "/sys/power/cpufreq_max_limit";
const std::string gBatCdevPath = "/sys/class/power_supply/battery/siop_level";

const TemperatureThreshold gSkinThreshold = {
        .type = TemperatureType::SKIN,
        .name = "SKIN",
        .hotThrottlingThresholds = {36.0f, 38.0f, 40.0f, 42.0f, 46.0f, 55.0f, 85.0f},
        .coldThrottlingThresholds = {34.0f, 36.0f, 38.0f, 40.0f, 44.0f, 50.0f, 60.0f},
};

Thermal* gThermal = nullptr;
NotifyListenersFn gNotifyFn = nullptr;
TemperatureProvider* gProvider = nullptr;
const std::map<std::string, TemperatureType>* gTypes = nullptr;

}  // namespace

int readCurCdevState(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        return 0;
    }
    std::string line;
    if (!std::getline(ifs, line)) {
        return 0;
    }
    return std::atoi(line.c_str());
}

void initThermalCore(Thermal* thermal, NotifyListenersFn notifyFn) {
    gThermal = thermal;
    gNotifyFn = notifyFn;

    gProvider = TemperatureProvider::getInstance();
    gTypes = gProvider->getTypes();

    {
        std::lock_guard<std::mutex> lock(gSeverityMutex);
        for (const auto& entry : *gTypes) {
            gSeverityMap[entry.second] = ThrottlingSeverity::NONE;
        }
    }

    gCoolingDevices.clear();
    gCoolingDevices[CoolingType::CPU].push_back(gCpuCdevPath);
    gCoolingDevices[CoolingType::BATTERY].push_back(gBatCdevPath);

    gProvider->start(kNormalPollingPeriodMs, onPollingOccurred);
}

void onPollingOccurred(const std::map<std::string, int>& /* temps */) {
    std::vector<Temperature> temperatures;
    getCurrentTemperaturesImpl(false, TemperatureType::UNKNOWN, temperatures);

    if (gThermal != nullptr && gNotifyFn != nullptr) {
        (gThermal->*gNotifyFn)(temperatures);
    }
}

ThrottlingSeverity getThrottlingSeverity(TemperatureType type, float tempC,
                                         const std::string& name) {
    if (name != "BAT" && name.find("SKIN") == std::string::npos) {
        return ThrottlingSeverity::NONE;
    }

    std::lock_guard<std::mutex> lock(gSeverityMutex);
    ThrottlingSeverity prev = gSeverityMap[type];
    ThrottlingSeverity next = prev;

    if (type == TemperatureType::BATTERY) {
        if (tempC >= gSkinThreshold.hotThrottlingThresholds[6]) {
            next = ThrottlingSeverity::SHUTDOWN;
        } else if (prev == ThrottlingSeverity::SHUTDOWN &&
                   tempC >= gSkinThreshold.coldThrottlingThresholds[6]) {
            next = ThrottlingSeverity::SHUTDOWN;
        } else if (tempC >= gSkinThreshold.hotThrottlingThresholds[5]) {
            next = ThrottlingSeverity::EMERGENCY;
        } else if (prev == ThrottlingSeverity::EMERGENCY &&
                   tempC >= gSkinThreshold.coldThrottlingThresholds[5]) {
            next = ThrottlingSeverity::EMERGENCY;
        } else {
            next = ThrottlingSeverity::NONE;
        }
    } else if (type == TemperatureType::SKIN) {
        int cur = static_cast<int>(prev);
        int level = cur;
        if (cur < static_cast<int>(ThrottlingSeverity::CRITICAL) &&
            tempC > gSkinThreshold.hotThrottlingThresholds[cur + 1]) {
            int candidate = cur;
            while (candidate < static_cast<int>(ThrottlingSeverity::CRITICAL) &&
                   gSkinThreshold.hotThrottlingThresholds[candidate + 1] <= tempC) {
                ++candidate;
            }
            level = candidate;
        } else if (cur > 0) {
            while (level > 0 && tempC < gSkinThreshold.coldThrottlingThresholds[level]) {
                --level;
            }
        }
        next = static_cast<ThrottlingSeverity>(level);
    }

    gSeverityMap[type] = next;
    return next;
}

void getCurrentTemperaturesImpl(bool filterType, TemperatureType type,
                                std::vector<Temperature>& temperatures) {
    temperatures.clear();
    if (gProvider == nullptr || gTypes == nullptr) {
        return;
    }

    std::map<std::string, int> tempMap = gProvider->getTemperatures();
    for (const auto& entry : tempMap) {
        auto typeIt = gTypes->find(entry.first);
        TemperatureType sensorType =
                (typeIt == gTypes->end()) ? TemperatureType::UNKNOWN : typeIt->second;

        bool match = filterType ? (sensorType == type) : (sensorType != TemperatureType::UNKNOWN);
        if (match && entry.second > kValidTempFloor) {
            Temperature t;
            t.type = sensorType;
            t.name = entry.first;
            t.value = static_cast<float>(static_cast<double>(entry.second) / 10.0);
            t.throttlingStatus = getThrottlingSeverity(t.type, t.value, t.name);
            temperatures.push_back(std::move(t));
        }
    }
}

void getTemperatureThresholdsImpl(bool filterType, TemperatureType type,
                                  std::vector<TemperatureThreshold>& thresholds) {
    thresholds.clear();
    if (gTypes == nullptr) {
        return;
    }

    if (filterType && type != TemperatureType::SKIN) {
        return;
    }

    for (const auto& entry : *gTypes) {
        if (entry.second == TemperatureType::SKIN) {
            TemperatureThreshold th = gSkinThreshold;
            th.name = entry.first;
            thresholds.push_back(std::move(th));
        }
    }
}

void getCurrentCoolingDevicesImpl(bool filterType, CoolingType type,
                                  std::vector<CoolingDevice>& coolingDevices) {
    coolingDevices.clear();
    for (const auto& entry : gCoolingDevices) {
        if (filterType && entry.first != type) {
            continue;
        }
        for (const auto& path : entry.second) {
            CoolingDevice cdev;
            cdev.type = entry.first;
            cdev.name = path;
            cdev.value = static_cast<int64_t>(readCurCdevState(path));
            cdev.powerLimitMw = 0;
            cdev.powerMw = 0;
            cdev.timeWindowMs = 0;
            coolingDevices.push_back(std::move(cdev));
        }
    }
}

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
