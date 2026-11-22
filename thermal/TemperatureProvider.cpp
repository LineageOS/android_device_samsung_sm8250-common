/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "Samsung-Thermal"

#include "TemperatureProvider.h"

#include <log/log.h>

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

namespace {
constexpr const char* kMercuryJsonPath = "/vendor/etc/mercury.json";
constexpr int kInitialDelayMs = 100;
constexpr int kModemEnableThreshold = 369;  // > 369 (37.0 C) enables conditional modem thermistors
TemperatureProvider* gInstance = nullptr;
}  // namespace

TemperatureProvider* TemperatureProvider::getInstance() {
    if (gInstance == nullptr) {
        gInstance = new TemperatureProvider();
    }
    return gInstance;
}

TemperatureProvider::TemperatureProvider()
    : mOverThreshold(true), mPeriodMs(0), mCallback(nullptr) {
    mGroups.push_back(std::make_unique<BasicThermistorGroup>());
    mGroups.push_back(std::make_unique<QcModemThermistorGroup>());

    mLrps = std::make_unique<Lrps>(kMercuryJsonPath);

    for (const auto& group : mGroups) {
        group->get_types(&mTypes);
    }
    mTypes["SKIN"] = TemperatureType::SKIN;

    update();
}

TemperatureProvider::~TemperatureProvider() {
    mTimer.kill();
}

std::map<std::string, int> TemperatureProvider::getTemperatures() const {
    std::lock_guard<std::mutex> lock(mTempsMutex);
    return mTemps;
}

void TemperatureProvider::update() {
    std::map<std::string, int> updatedTemps;
    for (const auto& group : mGroups) {
        group->get_temperatures(&updatedTemps);
    }

    int lrpMax = -999;
    if (mLrps->has_predictors()) {
        lrpMax = mLrps->get_temperatures(&updatedTemps);
    }
    if (mLrps->has_heatmap()) {
        mLrps->get_heatmap(&updatedTemps);
    }

    {
        std::lock_guard<std::mutex> lock(mTempsMutex);
        mTemps = std::move(updatedTemps);
    }

    bool overThreshold = (lrpMax > kModemEnableThreshold);
    if (mOverThreshold != overThreshold) {
        for (const auto& group : mGroups) {
            group->set_enabled(overThreshold);
        }
        mOverThreshold = overThreshold;
    }
}

void TemperatureProvider::start(int periodMs, PollingCallback callback) {
    mPeriodMs = periodMs;
    mCallback = callback;
    mTimer.set(kInitialDelayMs, timer_callback);
}

void TemperatureProvider::stop() {
    mTimer.kill();
}

void timer_callback(sigval /* sv */) {
    ALOGD("timer callback!");
    TemperatureProvider* provider = TemperatureProvider::getInstance();
    provider->getTimer().set(provider->getPeriodMs(), timer_callback);
    provider->update();
    PollingCallback cb = provider->getCallback();
    if (cb != nullptr) {
        cb(provider->getTemperatures());
    }
}

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
