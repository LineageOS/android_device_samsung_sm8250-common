/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <csignal>
#include <ctime>

class IntervalTimer {
  public:
    IntervalTimer();
    bool set(int ms, void (*callback)(sigval));
    int kill();

  private:
    timer_t mTimerId;
    void (*mCallback)(sigval);
};
