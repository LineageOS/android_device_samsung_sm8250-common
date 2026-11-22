/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <csignal>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <aidl/android/hardware/thermal/TemperatureType.h>

#include "IntervalTimer.h"
#include "Predictor.h"
#include "Thermistors.h"

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

using PollingCallback = void (*)(const std::map<std::string, int>&);

class TemperatureProvider {
  public:
    static TemperatureProvider* getInstance();

    TemperatureProvider();
    ~TemperatureProvider();

    void update();
    void start(int periodMs, PollingCallback callback);
    void stop();

    std::map<std::string, int> getTemperatures() const;
    const std::map<std::string, TemperatureType>* getTypes() const { return &mTypes; }
    int getPeriodMs() const { return mPeriodMs; }
    PollingCallback getCallback() const { return mCallback; }
    IntervalTimer& getTimer() { return mTimer; }

  private:
    bool mOverThreshold;
    mutable std::mutex mTempsMutex;
    std::map<std::string, int> mTemps;
    std::map<std::string, TemperatureType> mTypes;
    std::vector<std::unique_ptr<ThermistorGroup>> mGroups;
    std::unique_ptr<Lrps> mLrps;
    IntervalTimer mTimer;
    int mPeriodMs;
    PollingCallback mCallback;
};

void timer_callback(sigval sv);

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
