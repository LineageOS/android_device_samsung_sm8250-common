/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "Samsung-Thermal"

#include "IntervalTimer.h"

#include <cstring>

#include <log/log.h>

IntervalTimer::IntervalTimer() : mTimerId(nullptr), mCallback(nullptr) {}

bool IntervalTimer::set(int ms, void (*callback)(sigval)) {
    if (callback == nullptr) {
        return false;
    }

    if (mTimerId != nullptr && mCallback != callback) {
        kill();
    }

    if (mTimerId == nullptr) {
        struct sigevent sev;
        std::memset(&sev, 0, sizeof(sev));
        sev.sigev_notify = SIGEV_THREAD;
        sev.sigev_value.sival_ptr = this;
        sev.sigev_notify_function = callback;
        mCallback = callback;

        if (timer_create(CLOCK_MONOTONIC, &sev, &mTimerId) != 0) {
            ALOGE("fail create timer");
            mTimerId = nullptr;
            mCallback = nullptr;
            return false;
        }
    }

    struct itimerspec its{};
    its.it_value.tv_sec = ms / 1000;
    its.it_value.tv_nsec = (ms % 1000) * 1000000L;

    if (timer_settime(mTimerId, 0, &its, nullptr) != 0) {
        ALOGE("fail set timer");
        return false;
    }
    return true;
}

int IntervalTimer::kill() {
    int ret = 0;
    if (mTimerId != nullptr) {
        ret = timer_delete(mTimerId);
        mTimerId = nullptr;
        mCallback = nullptr;
    }
    return ret;
}
