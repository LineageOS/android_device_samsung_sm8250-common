/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <V2_0/SubHal.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace android {
namespace hardware {
namespace sensors {
namespace V2_0 {
namespace subhal {
namespace implementation {
namespace samsung {

using ::android::hardware::sensors::V1_0::Event;
using ::android::hardware::sensors::V1_0::OperationMode;
using ::android::hardware::sensors::V1_0::RateLevel;
using ::android::hardware::sensors::V1_0::Result;
using ::android::hardware::sensors::V1_0::SensorInfo;
using ::android::hardware::sensors::V1_0::SharedMemInfo;
using ::android::hardware::sensors::V2_0::implementation::IHalProxyCallback;
using ::android::hardware::sensors::V2_0::implementation::ISensorsSubHal;
using ::android::hardware::sensors::V2_0::implementation::ScopedWakelock;

class SensorsSubHal : public ISensorsSubHal {
  public:
    SensorsSubHal();
    ~SensorsSubHal() override = default;

    // ISensors
    Return<void> getSensorsList(ISensors::getSensorsList_cb callback) override;
    Return<Result> setOperationMode(OperationMode mode) override;
    Return<Result> activate(int32_t sensorHandle, bool enabled) override;
    Return<Result> batch(int32_t sensorHandle, int64_t samplingPeriodNs,
                         int64_t maxReportLatencyNs) override;
    Return<Result> flush(int32_t sensorHandle) override;
    Return<Result> injectSensorData(const Event& event) override;
    Return<void> registerDirectChannel(const SharedMemInfo& mem,
                                       ISensors::registerDirectChannel_cb callback) override;
    Return<Result> unregisterDirectChannel(int32_t channelHandle) override;
    Return<void> configDirectReport(int32_t sensorHandle, int32_t channelHandle, RateLevel rate,
                                    ISensors::configDirectReport_cb callback) override;

    // ISensorsSubHal
    Return<void> debug(const hidl_handle& fd, const hidl_vec<hidl_string>& args) override;
    const std::string getName() override;
    Return<Result> initialize(const sp<IHalProxyCallback>& halProxyCallback) override;

  private:
    class BackendCallback : public IHalProxyCallback {
      public:
        explicit BackendCallback(SensorsSubHal* parent) : mParent(parent) {}

        Return<void> onDynamicSensorsConnected(const hidl_vec<SensorInfo>& sensorInfos) override;
        Return<void> onDynamicSensorsDisconnected(const hidl_vec<int32_t>& sensorHandles) override;
        void postEvents(const std::vector<Event>& events, ScopedWakelock wakelock) override;
        ScopedWakelock createScopedWakelock(bool lock) override;

      private:
        SensorsSubHal* mParent;
    };

    SensorInfo buildAodSensorInfo(int32_t handle) const;
    Result activateAod(bool enabled);
    Result flushAod();
    Result injectHubCommand(int32_t hubHandle, const std::vector<uint8_t>& payload);
    void forwardBackendEvents(const std::vector<Event>& events, ScopedWakelock wakelock);
    ScopedWakelock createBackendWakelock(bool lock);
    Return<void> forwardDynamicSensorsConnected(const hidl_vec<SensorInfo>& sensorInfos);
    Return<void> forwardDynamicSensorsDisconnected(const hidl_vec<int32_t>& sensorHandles);
    std::string dumpState() const;

    std::unique_ptr<void, std::function<void(void*)>> mLibHandle;
    ISensorsSubHal* mBackend = nullptr;

    std::mutex mCallbackMutex;
    sp<IHalProxyCallback> mHalProxyCallback;
    sp<BackendCallback> mBackendCallback;

    // Serializes backend activate/inject sequences without blocking event delivery.
    std::mutex mControlMutex;

    mutable std::mutex mStateMutex;
    int32_t mSensorHubHandle = -1;
    int32_t mAodHandle = -1;
    bool mAodEnabled = false;
    bool mExternalHubEnabled = false;
    int32_t mLastBucket = -1;
};

}  // namespace samsung
}  // namespace implementation
}  // namespace subhal
}  // namespace V2_0
}  // namespace sensors
}  // namespace hardware
}  // namespace android
