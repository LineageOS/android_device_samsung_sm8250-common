/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <map>
#include <string>
#include <vector>

#include <aidl/android/hardware/thermal/CoolingDevice.h>
#include <aidl/android/hardware/thermal/CoolingType.h>
#include <aidl/android/hardware/thermal/Temperature.h>
#include <aidl/android/hardware/thermal/TemperatureThreshold.h>
#include <aidl/android/hardware/thermal/TemperatureType.h>
#include <aidl/android/hardware/thermal/ThrottlingSeverity.h>

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

class Thermal;

using NotifyListenersFn = void (Thermal::*)(const std::vector<Temperature>&);

void initThermalCore(Thermal* thermal, NotifyListenersFn notifyFn);
void onPollingOccurred(const std::map<std::string, int>& temps);

void getCurrentTemperaturesImpl(bool filterType, TemperatureType type,
                                std::vector<Temperature>& temperatures);
void getTemperatureThresholdsImpl(bool filterType, TemperatureType type,
                                  std::vector<TemperatureThreshold>& thresholds);
void getCurrentCoolingDevicesImpl(bool filterType, CoolingType type,
                                  std::vector<CoolingDevice>& coolingDevices);

ThrottlingSeverity getThrottlingSeverity(TemperatureType type, float tempC,
                                         const std::string& name);
int readCurCdevState(const std::string& path);

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
