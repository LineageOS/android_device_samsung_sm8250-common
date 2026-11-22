/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <memory>
#include <mutex>
#include <vector>

#include <aidl/android/hardware/thermal/BnThermal.h>
#include <android/binder_auto_utils.h>

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

struct CallbackSetting {
    CallbackSetting(std::shared_ptr<IThermalChangedCallback> callback, bool is_filter_type,
                    TemperatureType type)
        : callback(std::move(callback)), is_filter_type(is_filter_type), type(type) {}
    std::shared_ptr<IThermalChangedCallback> callback;
    bool is_filter_type;
    TemperatureType type;
};

struct CoolingCallbackSetting {
    CoolingCallbackSetting(std::shared_ptr<ICoolingDeviceChangedCallback> callback,
                           CoolingType type)
        : callback(std::move(callback)), type(type) {}
    std::shared_ptr<ICoolingDeviceChangedCallback> callback;
    CoolingType type;
};

class Thermal : public BnThermal {
  public:
    Thermal();
    ~Thermal() override = default;

    ndk::ScopedAStatus getCoolingDevices(std::vector<CoolingDevice>* out_devices) override;
    ndk::ScopedAStatus getCoolingDevicesWithType(CoolingType in_type,
                                                 std::vector<CoolingDevice>* out_devices) override;

    ndk::ScopedAStatus getTemperatures(std::vector<Temperature>* out_temperatures) override;
    ndk::ScopedAStatus getTemperaturesWithType(TemperatureType in_type,
                                               std::vector<Temperature>* out_temperatures) override;

    ndk::ScopedAStatus getTemperatureThresholds(
            std::vector<TemperatureThreshold>* out_temperatureThresholds) override;
    ndk::ScopedAStatus getTemperatureThresholdsWithType(
            TemperatureType in_type,
            std::vector<TemperatureThreshold>* out_temperatureThresholds) override;

    ndk::ScopedAStatus registerThermalChangedCallback(
            const std::shared_ptr<IThermalChangedCallback>& in_callback) override;
    ndk::ScopedAStatus registerThermalChangedCallbackWithType(
            const std::shared_ptr<IThermalChangedCallback>& in_callback,
            TemperatureType in_type) override;
    ndk::ScopedAStatus unregisterThermalChangedCallback(
            const std::shared_ptr<IThermalChangedCallback>& in_callback) override;

    ndk::ScopedAStatus registerCoolingDeviceChangedCallbackWithType(
            const std::shared_ptr<ICoolingDeviceChangedCallback>& in_callback,
            CoolingType in_type) override;
    ndk::ScopedAStatus unregisterCoolingDeviceChangedCallback(
            const std::shared_ptr<ICoolingDeviceChangedCallback>& in_callback) override;

    ndk::ScopedAStatus forecastSkinTemperature(int32_t in_forecastSeconds,
                                               float* _aidl_return) override;

    void notifyToListeners(const std::vector<Temperature>& temperatures);

  private:
    static void onThermalCallbackDied(void* cookie);
    static void onCoolingCallbackDied(void* cookie);
    void cleanupDeadThermalCallbacks();
    void cleanupDeadCoolingCallbacks();

    ndk::ScopedAStatus registerThermalChangedCallbackInternal(
            const std::shared_ptr<IThermalChangedCallback>& in_callback, bool is_filter_type,
            TemperatureType in_type);

    std::mutex mThermalCallbackMutex;
    std::vector<CallbackSetting> mThermalCallbacks;
    ndk::ScopedAIBinder_DeathRecipient mThermalDeathRecipient;

    std::mutex mCoolingCallbackMutex;
    std::vector<CoolingCallbackSetting> mCoolingCallbacks;
    ndk::ScopedAIBinder_DeathRecipient mCoolingDeathRecipient;
};

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
