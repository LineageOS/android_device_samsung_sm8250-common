/*
 * Copyright (C) The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Thermistors.h"

#include <cstdlib>
#include <fstream>
#include <sys/stat.h>

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

namespace {
constexpr int kTempUnavailable = -999;
constexpr int kTempReadError = -888;
constexpr int kTempDisabled = -777;
constexpr int kMaxThermalZones = 101;  // thermal_zone0 .. thermal_zone100
}  // namespace

ReadableThermistor::ReadableThermistor(std::string name, TemperatureType type,
                                       std::vector<std::string> paths, double scale,
                                       bool conditional, bool init_enabled)
    : Thermistor(std::move(name), type, conditional, init_enabled),
      mScale(scale),
      mAvailable(false) {
    mPath = get_available_path(paths);
}

ReadableThermistor::ReadableThermistor(std::string name, TemperatureType type, std::string path,
                                       double scale, bool conditional, bool init_enabled)
    : Thermistor(std::move(name), type, conditional, init_enabled),
      mScale(scale),
      mAvailable(false) {
    std::vector<std::string> paths{std::move(path)};
    mPath = get_available_path(paths);
}

std::string ReadableThermistor::get_available_path(const std::vector<std::string>& paths) {
    for (const auto& candidate : paths) {
        struct stat st {};
        if (stat(candidate.c_str(), &st) == 0) {
            mAvailable = true;
            std::ifstream ifs(candidate);
            if (ifs.is_open()) {
                return candidate;
            }
        }
    }
    return {};
}

bool ReadableThermistor::is_available() const {
    if (mPath.empty()) {
        return false;
    }
    std::ifstream ifs(mPath);
    return ifs.is_open();
}

int ReadableThermistor::get_temperature() const {
    int temp = kTempUnavailable;
    if (mAvailable) {
        temp = mEnabled ? kTempReadError : kTempDisabled;
    }

    if (!mEnabled || mPath.empty()) {
        return temp;
    }

    std::ifstream ifs(mPath);
    if (ifs.is_open()) {
        std::string line;
        if (std::getline(ifs, line)) {
            int raw = std::atoi(line.c_str());
            temp = static_cast<int>(static_cast<double>(raw) / mScale);
        }
    }
    return temp;
}

void ThermistorGroup::set_enabled(bool enabled) {
    for (const auto& t : mThermistors) {
        t->set_enabled(!t->is_conditional() || enabled);
    }
}

void ThermistorGroup::get_temperatures(std::map<std::string, int>* temps) {
    for (const auto& t : mThermistors) {
        (*temps)[t->get_name()] = t->get_temperature();
    }
}

void ThermistorGroup::get_types(std::map<std::string, TemperatureType>* types) {
    for (const auto& t : mThermistors) {
        (*types)[t->get_name()] = t->get_type();
    }
}

BasicThermistorGroup::BasicThermistorGroup() {
    auto add_if_available = [this](std::unique_ptr<ReadableThermistor> t) {
        if (t->is_available()) {
            mThermistors.push_back(std::move(t));
        }
    };

    add_if_available(std::make_unique<ReadableThermistor>(
            "AP", TemperatureType::CPU,
            std::vector<std::string>{
                    "/sys/class/sec/sec-thermistor/temperature",
                    "/sys/devices/platform/sec-thermistor/temperature",
                    "/sys/class/sec/sec-ap-thermistor/temperature",
            },
            1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "BAT", TemperatureType::BATTERY,
            std::string("/sys/class/power_supply/battery/temp"), 1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "SUBBAT", TemperatureType::BATTERY,
            std::string("/sys/class/power_supply/battery/sub_bat_temp"), 1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "SUBBATRAW", TemperatureType::BATTERY,
            std::string("/sys/class/power_supply/battery/sub_bat_temp_raw"), 1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "USB", TemperatureType::USB_PORT,
            std::string("/sys/class/power_supply/battery/usb_temp"), 1.0, false, true));

    // AOSP TemperatureType has no CHARGER enum; map battery/chg_temp & dchg_temp to BATTERY.
    add_if_available(std::make_unique<ReadableThermistor>(
            "CHG", TemperatureType::BATTERY,
            std::string("/sys/class/power_supply/battery/chg_temp"), 1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "DC", TemperatureType::BATTERY,
            std::string("/sys/class/power_supply/battery/dchg_temp"), 1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "PA", TemperatureType::POWER_AMPLIFIER,
            std::vector<std::string>{
                    "/sys/class/sec/sec-pa-thermistor/temperature",
                    "/sys/class/sec/sec-lte-thermistor/temperature",
            },
            1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "CP", TemperatureType::MODEM,
            std::vector<std::string>{
                    "/sys/class/sec/sec-cp-thermistor/temperature",
                    "/sys/class/sec/sec-nr-thermistor/temperature",
            },
            1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "MMW", TemperatureType::MODEM,
            std::string("/sys/class/sec/sec-mmw-thermistor/temperature"), 1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "MMW1", TemperatureType::MODEM,
            std::string("/sys/class/sec/sec-mmw1-thermistor/temperature"), 1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "WIFI", TemperatureType::WIFI,
            std::string("/sys/class/sec/sec-wf-thermistor/temperature"), 1.0, false, true));

    // Generic board/back/LRP thermistors; kept UNKNOWN so only virtual "SKIN"
    // carries TemperatureType::SKIN per VTS SkinTemperatureThresholdsTest.
    add_if_available(std::make_unique<ReadableThermistor>(
            "BLK", TemperatureType::UNKNOWN,
            std::vector<std::string>{
                    "/sys/class/sec/sec-bk-thermistor/temperature",
                    "/sys/class/power_supply/battery/blkt_temp",
            },
            1.0, false, true));

    add_if_available(std::make_unique<ReadableThermistor>(
            "LRPTHM", TemperatureType::UNKNOWN,
            std::string("/sys/class/sec/sec-lp-thermistor/temperature"), 1.0, false, true));

    auto cf = std::make_unique<ReadableThermistor>(
            "CF", TemperatureType::FLASHLIGHT,
            std::vector<std::string>{
                    "/sys/class/sec/sec-cf-thermistor/temperature",
                    "/sys/class/sec/sec-flash-thermistor/temperature",
            },
            1.0, false, true);
    if (cf->is_available()) {
        mThermistors.push_back(std::move(cf));
    } else {
        for (int i = 0; i < kMaxThermalZones; ++i) {
            std::string typePath =
                    "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/type";
            std::ifstream ifs(typePath);
            if (!ifs.is_open()) {
                continue;
            }
            std::string zoneType;
            if (std::getline(ifs, zoneType) &&
                zoneType.find("camera-flash") != std::string::npos) {
                std::string tempPath =
                        "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/temp";
                add_if_available(std::make_unique<ReadableThermistor>(
                        "CF", TemperatureType::FLASHLIGHT, tempPath, 100.0, false, true));
                break;
            }
        }
    }
}

QcModemThermistorGroup::QcModemThermistorGroup() {
    const std::map<std::string, std::string> zoneToName = {
            {"modem-0-usr", "CPTSENS"},
            {"modem-1-usr", "CPTSENS1"},
            {"modem-ambient-usr", "ANT0THM"},
            {"modem-mmw0-usr", "ANT0TSENS"},
            {"modem-mmw1-usr", "ANT1TSENS"},
            {"modem-lte-sub6-pa2", "ANT2THM"},
            {"modem-mmw2-usr", "ANT2TSENS"},
            {"modem-lte-sub6-pa1", "PATHM"},
            {"mmw-pa1-usr", "CPTHM"},
            {"modem-mmw-pa3-usr", "MMWTHM"},
    };

    for (int i = 0; i < kMaxThermalZones; ++i) {
        std::string typePath = "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/type";
        std::ifstream ifs(typePath);
        if (!ifs.is_open()) {
            continue;
        }
        std::string zoneType;
        if (!std::getline(ifs, zoneType)) {
            continue;
        }
        auto it = zoneToName.find(zoneType);
        if (it == zoneToName.end()) {
            continue;
        }

        const std::string& sensorName = it->second;
        TemperatureType tempType = (sensorName.find("PA") != std::string::npos)
                                           ? TemperatureType::POWER_AMPLIFIER
                                           : TemperatureType::MODEM;
        std::string tempPath = "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/temp";

        auto t = std::make_unique<ReadableThermistor>(sensorName, tempType, tempPath, 100.0, true,
                                                      true);
        if (t->is_available()) {
            mThermistors.push_back(std::move(t));
        }
    }
}

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
