/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "Samsung-Thermal"

#include <cstdlib>
#include <memory>
#include <string>

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Thermal.h"

using ::aidl::android::hardware::thermal::impl::samsung::Thermal;

int main() {
    LOG(INFO) << "Samsung Thermal AIDL HAL Service starting...";

    ABinderProcess_setThreadPoolMaxThreadCount(0);
    std::shared_ptr<Thermal> thermal = ndk::SharedRefBase::make<Thermal>();

    const std::string instance = std::string() + Thermal::descriptor + "/default";
    binder_status_t status =
            AServiceManager_addService(thermal->asBinder().get(), instance.c_str());
    if (status != STATUS_OK) {
        LOG(ERROR) << "Could not register service for Thermal HAL (" << status << ")";
        return EXIT_FAILURE;
    }

    LOG(INFO) << "Thermal AIDL HAL Service started successfully.";
    ABinderProcess_joinThreadPool();

    LOG(ERROR) << "Thermal Service is shutting down.";
    return EXIT_FAILURE;
}
