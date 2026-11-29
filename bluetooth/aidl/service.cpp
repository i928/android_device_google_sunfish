/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "android.hardware.bluetooth-service.sunfish"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <hidl/HidlTransportSupport.h>
#include <hidl/LegacySupport.h>

#include "BluetoothHci.h"

using aidl::android::hardware::bluetooth::impl::BluetoothHci;
using android::hardware::configureRpcThreadpool;
using android::hardware::joinRpcThreadpool;
using android::hardware::registerPassthroughServiceImplementation;

// Google coexistence HALs served by the stock service-qti. Their impls link
// android.hardware.bluetooth@1.0-impl-qti.so and share its state, so they must
// live in this process, registered after BluetoothHci has loaded that library.
static const char* const kHidlPassthrough[] = {
        "hardware.google.bluetooth.sar@1.0::IBluetoothSar",
        "hardware.google.bluetooth.bt_channel_avoidance@1.0::IBTChannelAvoidance",
};

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    auto hci = ndk::SharedRefBase::make<BluetoothHci>();
    const std::string instance = std::string() + BluetoothHci::descriptor + "/default";
    if (AServiceManager_addService(hci->asBinder().get(), instance.c_str()) != STATUS_OK) {
        LOG(FATAL) << "Could not register " << instance;
    }

    LOG(INFO) << instance << " ready";

    configureRpcThreadpool(1, true /* callerWillJoin */);
    for (const char* fqName : kHidlPassthrough) {
        if (registerPassthroughServiceImplementation(fqName) != android::OK) {
            LOG(ERROR) << "Could not register " << fqName;
        } else {
            LOG(INFO) << fqName << "/default ready";
        }
    }
    joinRpcThreadpool();
    return EXIT_FAILURE;  // should not be reached
}
