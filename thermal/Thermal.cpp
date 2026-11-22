/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "Samsung-Thermal"

#include "Thermal.h"

#include <algorithm>

#include <android-base/logging.h>
#include <android/binder_ibinder.h>

#include "ThermalCore.h"

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

using ::ndk::ScopedAStatus;

namespace {

bool interfacesEqual(const std::shared_ptr<::ndk::ICInterface>& left,
                     const std::shared_ptr<::ndk::ICInterface>& right) {
    if (left == nullptr || right == nullptr || !left->isRemote() || !right->isRemote()) {
        return left == right;
    }
    return left->asBinder() == right->asBinder();
}

}  // namespace

Thermal::Thermal()
    : mThermalDeathRecipient(AIBinder_DeathRecipient_new(Thermal::onThermalCallbackDied)),
      mCoolingDeathRecipient(AIBinder_DeathRecipient_new(Thermal::onCoolingCallbackDied)) {
    LOG(INFO) << "init samsung thermal AIDL HAL";
    initThermalCore(this, &Thermal::notifyToListeners);
}

void Thermal::onThermalCallbackDied(void* cookie) {
    auto* self = static_cast<Thermal*>(cookie);
    if (self != nullptr) {
        self->cleanupDeadThermalCallbacks();
    }
}

void Thermal::onCoolingCallbackDied(void* cookie) {
    auto* self = static_cast<Thermal*>(cookie);
    if (self != nullptr) {
        self->cleanupDeadCoolingCallbacks();
    }
}

void Thermal::cleanupDeadThermalCallbacks() {
    std::lock_guard<std::mutex> lock(mThermalCallbackMutex);
    mThermalCallbacks.erase(
            std::remove_if(mThermalCallbacks.begin(), mThermalCallbacks.end(),
                           [](const CallbackSetting& c) {
                               bool dead = (c.callback == nullptr) ||
                                           !AIBinder_isAlive(c.callback->asBinder().get());
                               if (dead) {
                                   LOG(INFO) << "thermal callback listener died, removing";
                               }
                               return dead;
                           }),
            mThermalCallbacks.end());
}

void Thermal::cleanupDeadCoolingCallbacks() {
    std::lock_guard<std::mutex> lock(mCoolingCallbackMutex);
    mCoolingCallbacks.erase(
            std::remove_if(mCoolingCallbacks.begin(), mCoolingCallbacks.end(),
                           [](const CoolingCallbackSetting& c) {
                               bool dead = (c.callback == nullptr) ||
                                           !AIBinder_isAlive(c.callback->asBinder().get());
                               if (dead) {
                                   LOG(INFO) << "cooling callback listener died, removing";
                               }
                               return dead;
                           }),
            mCoolingCallbacks.end());
}

void Thermal::notifyToListeners(const std::vector<Temperature>& temperatures) {
    std::vector<CallbackSetting> callbacks;
    {
        std::lock_guard<std::mutex> lock(mThermalCallbackMutex);
        if (mThermalCallbacks.empty()) {
            return;
        }
        callbacks = mThermalCallbacks;
    }

    for (const auto& cb : callbacks) {
        for (const auto& temp : temperatures) {
            if (!cb.is_filter_type || temp.type == cb.type) {
                cb.callback->notifyThrottling(temp);
            }
        }
    }
}

ScopedAStatus Thermal::getCoolingDevices(std::vector<CoolingDevice>* out_devices) {
    if (out_devices == nullptr) {
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr output vector");
    }
    getCurrentCoolingDevicesImpl(false, CoolingType::FAN, *out_devices);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::getCoolingDevicesWithType(CoolingType in_type,
                                                 std::vector<CoolingDevice>* out_devices) {
    if (out_devices == nullptr) {
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr output vector");
    }
    getCurrentCoolingDevicesImpl(true, in_type, *out_devices);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::getTemperatures(std::vector<Temperature>* out_temperatures) {
    if (out_temperatures == nullptr) {
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr output vector");
    }
    getCurrentTemperaturesImpl(false, TemperatureType::UNKNOWN, *out_temperatures);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::getTemperaturesWithType(TemperatureType in_type,
                                               std::vector<Temperature>* out_temperatures) {
    if (out_temperatures == nullptr) {
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr output vector");
    }
    getCurrentTemperaturesImpl(true, in_type, *out_temperatures);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::getTemperatureThresholds(
        std::vector<TemperatureThreshold>* out_temperatureThresholds) {
    if (out_temperatureThresholds == nullptr) {
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr output vector");
    }
    getTemperatureThresholdsImpl(false, TemperatureType::UNKNOWN, *out_temperatureThresholds);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::getTemperatureThresholdsWithType(
        TemperatureType in_type, std::vector<TemperatureThreshold>* out_temperatureThresholds) {
    if (out_temperatureThresholds == nullptr) {
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr output vector");
    }
    getTemperatureThresholdsImpl(true, in_type, *out_temperatureThresholds);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::registerThermalChangedCallbackInternal(
        const std::shared_ptr<IThermalChangedCallback>& in_callback, bool is_filter_type,
        TemperatureType in_type) {
    if (in_callback == nullptr) {
        LOG(ERROR) << "Invalid nullptr callback";
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr callback");
    }

    {
        std::lock_guard<std::mutex> lock(mThermalCallbackMutex);
        if (std::any_of(mThermalCallbacks.begin(), mThermalCallbacks.end(),
                        [&](const CallbackSetting& c) {
                            return interfacesEqual(c.callback, in_callback);
                        })) {
            LOG(ERROR) << "Same callback interface registered already";
            return ScopedAStatus::fromExceptionCodeWithMessage(
                    EX_ILLEGAL_ARGUMENT, "Same callback interface registered already");
        }

        mThermalCallbacks.emplace_back(in_callback, is_filter_type, in_type);
    }

    if (in_callback->isRemote()) {
        AIBinder_linkToDeath(in_callback->asBinder().get(), mThermalDeathRecipient.get(), this);
    }
    LOG(INFO) << "A callback has been registered to ThermalHAL, isFilter: " << is_filter_type
              << " Type: " << toString(in_type);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::registerThermalChangedCallback(
        const std::shared_ptr<IThermalChangedCallback>& in_callback) {
    return registerThermalChangedCallbackInternal(in_callback, false, TemperatureType::UNKNOWN);
}

ScopedAStatus Thermal::registerThermalChangedCallbackWithType(
        const std::shared_ptr<IThermalChangedCallback>& in_callback, TemperatureType in_type) {
    return registerThermalChangedCallbackInternal(in_callback, true, in_type);
}

ScopedAStatus Thermal::unregisterThermalChangedCallback(
        const std::shared_ptr<IThermalChangedCallback>& in_callback) {
    if (in_callback == nullptr) {
        LOG(ERROR) << "Invalid nullptr callback";
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr callback");
    }

    std::shared_ptr<IThermalChangedCallback> removedCallback;
    {
        std::lock_guard<std::mutex> lock(mThermalCallbackMutex);
        for (auto it = mThermalCallbacks.begin(); it != mThermalCallbacks.end(); ++it) {
            if (interfacesEqual(it->callback, in_callback)) {
                LOG(INFO) << "A callback has been unregistered from ThermalHAL, isFilter: "
                          << it->is_filter_type << " Type: " << toString(it->type);
                removedCallback = std::move(it->callback);
                mThermalCallbacks.erase(it);
                break;
            }
        }
    }

    if (removedCallback == nullptr) {
        LOG(ERROR) << "The callback was not registered before";
        return ScopedAStatus::fromExceptionCodeWithMessage(
                EX_ILLEGAL_ARGUMENT, "The callback was not registered before");
    }
    if (removedCallback->isRemote()) {
        AIBinder_unlinkToDeath(removedCallback->asBinder().get(), mThermalDeathRecipient.get(),
                               this);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::registerCoolingDeviceChangedCallbackWithType(
        const std::shared_ptr<ICoolingDeviceChangedCallback>& in_callback, CoolingType in_type) {
    if (in_callback == nullptr) {
        LOG(ERROR) << "Invalid nullptr cooling callback";
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr callback");
    }

    {
        std::lock_guard<std::mutex> lock(mCoolingCallbackMutex);
        if (std::any_of(mCoolingCallbacks.begin(), mCoolingCallbacks.end(),
                        [&](const CoolingCallbackSetting& c) {
                            return interfacesEqual(c.callback, in_callback);
                        })) {
            LOG(ERROR) << "Same cooling callback interface registered already";
            return ScopedAStatus::fromExceptionCodeWithMessage(
                    EX_ILLEGAL_ARGUMENT, "Same callback interface registered already");
        }

        mCoolingCallbacks.emplace_back(in_callback, in_type);
    }

    if (in_callback->isRemote()) {
        AIBinder_linkToDeath(in_callback->asBinder().get(), mCoolingDeathRecipient.get(), this);
    }
    LOG(INFO) << "A cooling callback has been registered to ThermalHAL, Type: "
              << toString(in_type);
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::unregisterCoolingDeviceChangedCallback(
        const std::shared_ptr<ICoolingDeviceChangedCallback>& in_callback) {
    if (in_callback == nullptr) {
        LOG(ERROR) << "Invalid nullptr cooling callback";
        return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                           "Invalid nullptr callback");
    }

    std::shared_ptr<ICoolingDeviceChangedCallback> removedCallback;
    {
        std::lock_guard<std::mutex> lock(mCoolingCallbackMutex);
        for (auto it = mCoolingCallbacks.begin(); it != mCoolingCallbacks.end(); ++it) {
            if (interfacesEqual(it->callback, in_callback)) {
                removedCallback = std::move(it->callback);
                mCoolingCallbacks.erase(it);
                break;
            }
        }
    }

    if (removedCallback == nullptr) {
        LOG(ERROR) << "The cooling callback was not registered before";
        return ScopedAStatus::fromExceptionCodeWithMessage(
                EX_ILLEGAL_ARGUMENT, "The callback was not registered before");
    }
    if (removedCallback->isRemote()) {
        AIBinder_unlinkToDeath(removedCallback->asBinder().get(), mCoolingDeathRecipient.get(),
                               this);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus Thermal::forecastSkinTemperature(int32_t /* in_forecastSeconds */,
                                               float* /* _aidl_return */) {
    return ScopedAStatus::fromExceptionCodeWithMessage(
            EX_UNSUPPORTED_OPERATION, "Skin temperature forecasting is not supported");
}

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
