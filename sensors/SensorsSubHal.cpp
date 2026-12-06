/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "SensorsSubHal.h"

#include <android-base/logging.h>
#include <android-base/stringprintf.h>
#include <dlfcn.h>
#include <unistd.h>
#include <utils/SystemClock.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <utility>

namespace android {
namespace hardware {
namespace sensors {
namespace V2_0 {
namespace subhal {
namespace implementation {
namespace samsung {

namespace {

using ::android::hardware::sensors::V1_0::MetaDataEventType;
using ::android::hardware::sensors::V1_0::SensorFlagBits;
using ::android::hardware::sensors::V1_0::SensorType;

constexpr const char* kBackendLibName = "sensors.ssc.so";
constexpr const char* kSensorHubTypeString = "com.samsung.sensor.sensorhubs";
constexpr uint32_t kSensorHubType = 0x10032;

constexpr const char* kAodBrightnessSensorName = "Samsung AOD Brightness Sensor";
constexpr const char* kAodBrightnessSensorTypeString = "com.samsung.sensor.aod_brightness";
constexpr uint32_t kAodBrightnessSensorType =
        static_cast<uint32_t>(SensorType::DEVICE_PRIVATE_BASE) + 0x72;
constexpr int32_t kDefaultAodHandle = 0x20001;

// Samsung SensorHub / DevicePhysicalContextMonitor (DPCM) protocol constants.
constexpr uint8_t kInstLibAdd = 0xB1;
constexpr uint8_t kInstLibRemove = 0xB2;
constexpr uint8_t kInstLibPutValue = 0xC1;
constexpr uint8_t kCategorySetProperty = 0x17;
constexpr uint8_t kTypeDpcm = 0x38;

// DPCM property sub-commands (DevicePhysicalContextMonitorRunner.setPropertyValue):
//   property 83 (dataType 0x03, sub 0x01): brightness control mode (3 = 4-step auto brightness)
//   property 87/88 (dataType 0x04): scenario ON/OFF bitmasks (0x00 ON / 0x7F OFF disables
//   unrelated pocket/overturn/prox scenarios on SLPI while keeping AOD lux bucketing active).
constexpr uint8_t kDpcmDataTypeConfig = 0x03;
constexpr uint8_t kDpcmDataTypeScenario = 0x04;
constexpr uint8_t kDpcmConfigBrightnessMode = 0x01;
constexpr uint8_t kDpcmBrightnessAuto4Step = 0x03;
constexpr uint8_t kDpcmScenarioEnable = 0x01;
constexpr uint8_t kDpcmScenarioDisable = 0x02;
constexpr uint8_t kDpcmAllScenariosMask = 0x7F;

// Incoming DPCM event header and brightness fields:
//   [0]=0x01 (INST_LIBRARY), [1]=0x01 (TYPE_LIBRARY), [2]=0x38 (DPCM),
//   [3]=0x01 (sub-type), [4]=0x01 (aodStatusList),
//   [5]=AODStatus (101..104 -> AOSP doze brightness buckets 1..4),
//   [6]=AODReason (12 = brightness change).
constexpr uint8_t kEvtInstLibrary = 0x01;
constexpr uint8_t kEvtTypeLibrary = 0x01;
constexpr uint8_t kEvtDpcmSubType = 0x01;
constexpr uint8_t kEvtDpcmMsgStatus = 0x01;
constexpr uint8_t kEvtAodReasonBrightness = 12;
constexpr uint8_t kEvtAodBrightnessMin = 101;
constexpr uint8_t kEvtAodBrightnessMax = 104;
constexpr int32_t kAodBucketBase = 1;

// Single-packet SensorHubDataWriter fast-path payload limit (< 56 bytes).
constexpr size_t kMaxSinglePacketPayload = 55;

using SensorsHalGetSubHalFunc = ISensorsSubHal* (*)(uint32_t*);

bool parseAodBrightnessEvent(const Event& ev, int32_t* outBucket) {
    const uint8_t* data = reinterpret_cast<const uint8_t*>(ev.u.data.data());
    uint32_t totalLen = 0;
    uint16_t startIdx = 0;
    uint16_t endIdx = 0;
    std::memcpy(&totalLen, data, sizeof(totalLen));
    std::memcpy(&startIdx, data + 4, sizeof(startIdx));
    std::memcpy(&endIdx, data + 6, sizeof(endIdx));

    if (startIdx != 0 || endIdx < startIdx) {
        return false;
    }

    const uint32_t packetLen = static_cast<uint32_t>(endIdx - startIdx + 1);
    if (packetLen < 7 || packetLen > 56) {
        return false;
    }

    const uint8_t* raw = data + 8;
    if (raw[0] != kEvtInstLibrary || raw[1] != kEvtTypeLibrary || raw[2] != kTypeDpcm ||
        raw[3] != kEvtDpcmSubType || raw[4] != kEvtDpcmMsgStatus) {
        return false;
    }

    const uint8_t aodStatus = raw[5];
    const uint8_t aodReason = raw[6];
    if (aodReason != kEvtAodReasonBrightness || aodStatus < kEvtAodBrightnessMin ||
        aodStatus > kEvtAodBrightnessMax) {
        return false;
    }

    *outBucket = static_cast<int32_t>(aodStatus - kEvtAodBrightnessMin) + kAodBucketBase;
    return true;
}

}  // namespace

SensorsSubHal::SensorsSubHal()
    : mLibHandle(dlopen(kBackendLibName, RTLD_NOW),
                 [](void* handle) {
                     if (handle != nullptr) {
                         dlclose(handle);
                     }
                 }),
      mBackendCallback(new BackendCallback(this)) {
    if (!mLibHandle) {
        LOG(FATAL) << "dlopen " << kBackendLibName << " failed: " << dlerror();
    }

    auto getSubHal = reinterpret_cast<SensorsHalGetSubHalFunc>(
            dlsym(mLibHandle.get(), "sensorsHalGetSubHal"));
    if (getSubHal == nullptr) {
        LOG(FATAL) << "sensorsHalGetSubHal is missing from " << kBackendLibName;
    }

    uint32_t version = 0;
    mBackend = getSubHal(&version);
    if (mBackend == nullptr || version != SUB_HAL_2_0_VERSION) {
        LOG(FATAL) << "sensorsHalGetSubHal failed for " << kBackendLibName
                   << ::android::base::StringPrintf(" (version=0x%x)", version);
    }

    LOG(INFO) << "Loaded backend sub-HAL " << kBackendLibName << " (" << mBackend->getName() << ")";
}

SensorInfo SensorsSubHal::buildAodSensorInfo(int32_t handle) const {
    SensorInfo info = {};
    info.sensorHandle = handle;
    info.name = kAodBrightnessSensorName;
    info.vendor = "The LineageOS Project";
    info.version = 1;
    info.type = static_cast<SensorType>(kAodBrightnessSensorType);
    info.typeAsString = kAodBrightnessSensorTypeString;
    info.maxRange = 4.0f;
    info.resolution = 1.0f;
    info.power = 0.05f;
    info.minDelay = 0;
    info.fifoReservedEventCount = 0;
    info.fifoMaxEventCount = 0;
    info.requiredPermission = "";
    info.maxDelay = 0;
    info.flags = static_cast<uint32_t>(SensorFlagBits::WAKE_UP) |
                 static_cast<uint32_t>(SensorFlagBits::ON_CHANGE_MODE);
    return info;
}

Return<void> SensorsSubHal::getSensorsList(ISensors::getSensorsList_cb callback) {
    return mBackend->getSensorsList([&](const hidl_vec<SensorInfo>& source) {
        std::vector<SensorInfo> sensors;
        sensors.reserve(source.size() + 1);

        int32_t sensorHubHandle = -1;
        int32_t maxHandle = 0;
        for (const auto& sensor : source) {
            sensors.push_back(sensor);
            maxHandle = std::max(maxHandle, sensor.sensorHandle);
            if (static_cast<uint32_t>(sensor.type) == kSensorHubType ||
                sensor.typeAsString == kSensorHubTypeString) {
                sensorHubHandle = sensor.sensorHandle;
            }
        }

        if (sensorHubHandle >= 0) {
            const int32_t aodHandle = std::max(maxHandle + 1, kDefaultAodHandle);
            {
                std::lock_guard<std::mutex> lock(mStateMutex);
                mSensorHubHandle = sensorHubHandle;
                mAodHandle = aodHandle;
            }
            sensors.push_back(buildAodSensorInfo(aodHandle));
            LOG(INFO) << "Exposed " << kAodBrightnessSensorTypeString
                      << ::android::base::StringPrintf(" (handle=0x%x, sensorHubHandle=0x%x)",
                                                       aodHandle, sensorHubHandle);
        } else {
            LOG(WARNING) << "Backend " << kBackendLibName << " did not expose "
                         << kSensorHubTypeString << "; AOD brightness sensor disabled";
        }

        callback(sensors);
    });
}

Return<Result> SensorsSubHal::setOperationMode(OperationMode mode) {
    return mBackend->setOperationMode(mode);
}

Result SensorsSubHal::injectHubCommand(int32_t hubHandle, const std::vector<uint8_t>& payload) {
    if (hubHandle < 0 || payload.empty() || payload.size() > kMaxSinglePacketPayload) {
        return Result::BAD_VALUE;
    }

    Event ev = {};
    ev.timestamp = ::android::elapsedRealtimeNano();
    ev.sensorHandle = hubHandle;
    ev.sensorType = static_cast<SensorType>(kSensorHubType);

    uint8_t* dst = reinterpret_cast<uint8_t*>(ev.u.data.data());
    const uint32_t mode = 0;
    const uint32_t len = static_cast<uint32_t>(payload.size());
    std::memcpy(dst, &mode, sizeof(mode));
    std::memcpy(dst + 4, &len, sizeof(len));
    std::memcpy(dst + 8, payload.data(), payload.size());

    return mBackend->injectSensorData(ev);
}

Result SensorsSubHal::activateAod(bool enabled) {
    std::lock_guard<std::mutex> controlLock(mControlMutex);

    int32_t hubHandle = -1;
    bool needHubActivate = false;
    bool needHubDeactivate = false;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        hubHandle = mSensorHubHandle;
        if (hubHandle < 0) {
            return Result::INVALID_OPERATION;
        }
        if (mAodEnabled == enabled) {
            return Result::OK;
        }
        mAodEnabled = enabled;
        mLastBucket = -1;
        needHubActivate = enabled && !mExternalHubEnabled;
        needHubDeactivate = !enabled && !mExternalHubEnabled;
    }

    if (enabled) {
        if (needHubActivate) {
            Result r = mBackend->activate(hubHandle, true);
            if (r != Result::OK) {
                LOG(ERROR) << "Failed to activate SensorHub handle " << hubHandle << ": "
                           << static_cast<int32_t>(r);
                std::lock_guard<std::mutex> lock(mStateMutex);
                mAodEnabled = false;
                return r;
            }
        }

        std::time_t now = std::time(nullptr);
        std::tm utc = {};
        gmtime_r(&now, &utc);

        // 1. Enable SLPI DPCM ("aod") algorithm.
        Result r = injectHubCommand(
                hubHandle, {kInstLibAdd, kTypeDpcm, 0x00, static_cast<uint8_t>(utc.tm_hour),
                            static_cast<uint8_t>(utc.tm_min), static_cast<uint8_t>(utc.tm_sec)});
        if (r != Result::OK) {
            LOG(ERROR) << "Failed to enable SLPI AOD algorithm: " << static_cast<int32_t>(r);
            if (needHubActivate) {
                (void)mBackend->activate(hubHandle, false);
            }
            std::lock_guard<std::mutex> lock(mStateMutex);
            mAodEnabled = false;
            return r;
        }

        // 2. Enable 4-step AOD auto brightness (buckets 0..3 -> AODStatus 101..104, reason 12).
        (void)injectHubCommand(
                hubHandle, {kInstLibPutValue, kCategorySetProperty, kTypeDpcm, kDpcmDataTypeConfig,
                            kDpcmConfigBrightnessMode, 0x00, kDpcmBrightnessAuto4Step});

        // 3. Disable unrelated pocket/overturn/prox scenarios on SLPI; keep brightness active.
        (void)injectHubCommand(
                hubHandle, {kInstLibPutValue, kCategorySetProperty, kTypeDpcm,
                            kDpcmDataTypeScenario, 0x00, 0x00, 0x00, 0x00, kDpcmScenarioEnable});
        (void)injectHubCommand(hubHandle, {kInstLibPutValue, kCategorySetProperty, kTypeDpcm,
                                           kDpcmDataTypeScenario, 0x00, 0x00, 0x00,
                                           kDpcmAllScenariosMask, kDpcmScenarioDisable});

        LOG(INFO) << "Activated SLPI AOD brightness sensor";
        return Result::OK;
    }

    // Disable SLPI DPCM ("aod") algorithm.
    (void)injectHubCommand(hubHandle, {kInstLibRemove, kTypeDpcm, 0x00, 0x00});
    if (needHubDeactivate) {
        (void)mBackend->activate(hubHandle, false);
    }

    LOG(INFO) << "Deactivated SLPI AOD brightness sensor";
    return Result::OK;
}

Return<Result> SensorsSubHal::activate(int32_t sensorHandle, bool enabled) {
    int32_t aodHandle = -1;
    int32_t hubHandle = -1;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        aodHandle = mAodHandle;
        hubHandle = mSensorHubHandle;
    }

    if (sensorHandle == aodHandle && aodHandle >= 0) {
        return activateAod(enabled);
    }

    if (sensorHandle == hubHandle && hubHandle >= 0) {
        std::lock_guard<std::mutex> controlLock(mControlMutex);
        bool forwardToBackend = true;
        {
            std::lock_guard<std::mutex> lock(mStateMutex);
            mExternalHubEnabled = enabled;
            if (!enabled && mAodEnabled) {
                // Keep SensorHub active while AOD brightness owns SLPI DPCM.
                forwardToBackend = false;
            }
        }
        if (forwardToBackend) {
            return mBackend->activate(sensorHandle, enabled);
        }
        return Result::OK;
    }

    return mBackend->activate(sensorHandle, enabled);
}

Return<Result> SensorsSubHal::batch(int32_t sensorHandle, int64_t samplingPeriodNs,
                                    int64_t maxReportLatencyNs) {
    int32_t aodHandle = -1;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        aodHandle = mAodHandle;
    }
    if (sensorHandle == aodHandle && aodHandle >= 0) {
        return Result::OK;
    }
    return mBackend->batch(sensorHandle, samplingPeriodNs, maxReportLatencyNs);
}

Result SensorsSubHal::flushAod() {
    int32_t aodHandle = -1;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        if (!mAodEnabled || mAodHandle < 0) {
            return Result::BAD_VALUE;
        }
        aodHandle = mAodHandle;
    }

    sp<IHalProxyCallback> callback;
    {
        std::lock_guard<std::mutex> lock(mCallbackMutex);
        callback = mHalProxyCallback;
    }
    if (callback == nullptr) {
        return Result::INVALID_OPERATION;
    }

    Event ev = {};
    ev.timestamp = 0;
    ev.sensorHandle = aodHandle;
    ev.sensorType = SensorType::META_DATA;
    ev.u.meta.what = MetaDataEventType::META_DATA_FLUSH_COMPLETE;
    std::vector<Event> events = {ev};
    callback->postEvents(events, callback->createScopedWakelock(false));
    return Result::OK;
}

Return<Result> SensorsSubHal::flush(int32_t sensorHandle) {
    int32_t aodHandle = -1;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        aodHandle = mAodHandle;
    }
    if (sensorHandle == aodHandle && aodHandle >= 0) {
        return flushAod();
    }
    return mBackend->flush(sensorHandle);
}

Return<Result> SensorsSubHal::injectSensorData(const Event& event) {
    int32_t aodHandle = -1;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        aodHandle = mAodHandle;
    }
    if (event.sensorHandle == aodHandle && aodHandle >= 0) {
        return Result::INVALID_OPERATION;
    }
    return mBackend->injectSensorData(event);
}

Return<void> SensorsSubHal::registerDirectChannel(const SharedMemInfo& mem,
                                                  ISensors::registerDirectChannel_cb callback) {
    return mBackend->registerDirectChannel(mem, callback);
}

Return<Result> SensorsSubHal::unregisterDirectChannel(int32_t channelHandle) {
    return mBackend->unregisterDirectChannel(channelHandle);
}

Return<void> SensorsSubHal::configDirectReport(int32_t sensorHandle, int32_t channelHandle,
                                               RateLevel rate,
                                               ISensors::configDirectReport_cb callback) {
    int32_t aodHandle = -1;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        aodHandle = mAodHandle;
    }
    if (sensorHandle == aodHandle && aodHandle >= 0) {
        callback(Result::BAD_VALUE, 0);
        return Void();
    }
    return mBackend->configDirectReport(sensorHandle, channelHandle, rate, callback);
}

std::string SensorsSubHal::dumpState() const {
    std::lock_guard<std::mutex> lock(mStateMutex);
    return ::android::base::StringPrintf(
            "Samsung AOD Brightness Sensor (SLPI DPCM):\n"
            "  aod_handle: 0x%x\n"
            "  sensorhub_handle: 0x%x\n"
            "  aod_enabled: %d\n"
            "  external_hub_enabled: %d\n"
            "  last_bucket: %d\n",
            mAodHandle, mSensorHubHandle, mAodEnabled ? 1 : 0, mExternalHubEnabled ? 1 : 0,
            mLastBucket);
}

Return<void> SensorsSubHal::debug(const hidl_handle& fd, const hidl_vec<hidl_string>& args) {
    if (fd.getNativeHandle() != nullptr && fd->numFds >= 1) {
        int dupFd = dup(fd->data[0]);
        if (dupFd >= 0) {
            if (FILE* out = fdopen(dupFd, "w"); out != nullptr) {
                std::string dump = dumpState();
                std::fwrite(dump.data(), 1, dump.size(), out);
                std::fclose(out);
            } else {
                close(dupFd);
            }
        }
    }
    return mBackend->debug(fd, args);
}

const std::string SensorsSubHal::getName() {
    return "Samsung-AOD-SubHAL";
}

Return<Result> SensorsSubHal::initialize(const sp<IHalProxyCallback>& halProxyCallback) {
    {
        std::lock_guard<std::mutex> controlLock(mControlMutex);
        int32_t hubHandle = -1;
        bool wasAodEnabled = false;
        {
            std::lock_guard<std::mutex> lock(mStateMutex);
            hubHandle = mSensorHubHandle;
            wasAodEnabled = mAodEnabled;
            mAodEnabled = false;
            mExternalHubEnabled = false;
            mLastBucket = -1;
        }
        if (wasAodEnabled && hubHandle >= 0) {
            (void)injectHubCommand(hubHandle, {kInstLibRemove, kTypeDpcm, 0x00, 0x00});
            (void)mBackend->activate(hubHandle, false);
        }
    }

    {
        std::lock_guard<std::mutex> lock(mCallbackMutex);
        mHalProxyCallback = halProxyCallback;
    }
    return mBackend->initialize(mBackendCallback);
}

void SensorsSubHal::forwardBackendEvents(const std::vector<Event>& events,
                                         ScopedWakelock wakelock) {
    sp<IHalProxyCallback> callback;
    {
        std::lock_guard<std::mutex> lock(mCallbackMutex);
        callback = mHalProxyCallback;
    }
    if (callback == nullptr) {
        return;
    }

    int32_t aodHandle = -1;
    int32_t hubHandle = -1;
    bool aodEnabled = false;
    bool externalHubEnabled = false;
    {
        std::lock_guard<std::mutex> lock(mStateMutex);
        aodHandle = mAodHandle;
        hubHandle = mSensorHubHandle;
        aodEnabled = mAodEnabled;
        externalHubEnabled = mExternalHubEnabled;
    }

    std::vector<Event> aodEvents;
    std::vector<Event> forwarded;
    forwarded.reserve(events.size());

    for (const auto& ev : events) {
        if (static_cast<uint32_t>(ev.sensorType) == kSensorHubType ||
            (hubHandle >= 0 && ev.sensorHandle == hubHandle)) {
            if (static_cast<uint32_t>(ev.sensorType) == kSensorHubType && aodEnabled &&
                aodHandle >= 0) {
                int32_t bucket = -1;
                if (parseAodBrightnessEvent(ev, &bucket)) {
                    bool shouldEmit = false;
                    {
                        std::lock_guard<std::mutex> lock(mStateMutex);
                        if (mAodEnabled && bucket != mLastBucket) {
                            mLastBucket = bucket;
                            shouldEmit = true;
                        }
                    }
                    if (shouldEmit) {
                        Event aodEv = {};
                        aodEv.timestamp =
                                ev.timestamp != 0 ? ev.timestamp : ::android::elapsedRealtimeNano();
                        aodEv.sensorHandle = aodHandle;
                        aodEv.sensorType = static_cast<SensorType>(kAodBrightnessSensorType);
                        aodEv.u.scalar = static_cast<float>(bucket);
                        aodEvents.push_back(aodEv);
                        LOG(INFO) << "SLPI AOD brightness bucket -> " << bucket;
                    }
                }
            }
            if (externalHubEnabled) {
                forwarded.push_back(ev);
            }
            continue;
        }
        forwarded.push_back(ev);
    }

    if (!aodEvents.empty()) {
        callback->postEvents(aodEvents, callback->createScopedWakelock(true));
    }
    if (!forwarded.empty()) {
        callback->postEvents(forwarded, std::move(wakelock));
    }
}

ScopedWakelock SensorsSubHal::createBackendWakelock(bool lock) {
    sp<IHalProxyCallback> callback;
    {
        std::lock_guard<std::mutex> lockGuard(mCallbackMutex);
        callback = mHalProxyCallback;
    }
    CHECK(callback != nullptr);
    return callback->createScopedWakelock(lock);
}

Return<void> SensorsSubHal::forwardDynamicSensorsConnected(
        const hidl_vec<SensorInfo>& sensorInfos) {
    sp<IHalProxyCallback> callback;
    {
        std::lock_guard<std::mutex> lock(mCallbackMutex);
        callback = mHalProxyCallback;
    }
    if (callback != nullptr) {
        return callback->onDynamicSensorsConnected(sensorInfos);
    }
    return Void();
}

Return<void> SensorsSubHal::forwardDynamicSensorsDisconnected(
        const hidl_vec<int32_t>& sensorHandles) {
    sp<IHalProxyCallback> callback;
    {
        std::lock_guard<std::mutex> lock(mCallbackMutex);
        callback = mHalProxyCallback;
    }
    if (callback != nullptr) {
        return callback->onDynamicSensorsDisconnected(sensorHandles);
    }
    return Void();
}

Return<void> SensorsSubHal::BackendCallback::onDynamicSensorsConnected(
        const hidl_vec<SensorInfo>& sensorInfos) {
    return mParent->forwardDynamicSensorsConnected(sensorInfos);
}

Return<void> SensorsSubHal::BackendCallback::onDynamicSensorsDisconnected(
        const hidl_vec<int32_t>& sensorHandles) {
    return mParent->forwardDynamicSensorsDisconnected(sensorHandles);
}

void SensorsSubHal::BackendCallback::postEvents(const std::vector<Event>& events,
                                                ScopedWakelock wakelock) {
    mParent->forwardBackendEvents(events, std::move(wakelock));
}

ScopedWakelock SensorsSubHal::BackendCallback::createScopedWakelock(bool lock) {
    return mParent->createBackendWakelock(lock);
}

}  // namespace samsung
}  // namespace implementation
}  // namespace subhal
}  // namespace V2_0
}  // namespace sensors
}  // namespace hardware
}  // namespace android

ISensorsSubHal* sensorsHalGetSubHal(uint32_t* version) {
    static ::android::hardware::sensors::V2_0::subhal::implementation::samsung::SensorsSubHal subHal;
    *version = SUB_HAL_2_0_VERSION;
    return &subHal;
}
