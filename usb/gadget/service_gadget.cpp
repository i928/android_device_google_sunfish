/*
 * Copyright (C) 2022 The Android Open Source Project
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


#define LOG_TAG "android.hardware.usb.gadget-service.sunfish"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <utils/Log.h>

#include "UsbGadget.h"

using ::aidl::android::hardware::usb::gadget::UsbGadget;

int main() {
    // Like the HIDL service: one binder thread plus the main thread, so a
    // getCurrentUsbFunctions() can be answered while setCurrentUsbFunctions()
    // waits for the ffs pull-up.
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    std::shared_ptr<UsbGadget> usbGadget = ndk::SharedRefBase::make<UsbGadget>();
    const std::string instance = std::string() + UsbGadget::descriptor + "/default";
    binder_status_t status =
            AServiceManager_addService(usbGadget->asBinder().get(), instance.c_str());
    if (status != STATUS_OK) {
        ALOGE("Cannot register USB Gadget HAL service");
        return EXIT_FAILURE;
    }

    ALOGI("USB gadget HAL Ready.");
    ABinderProcess_joinThreadPool();
    // Under normal cases, execution will not reach this line.
    ALOGI("USB gadget HAL failed to join thread pool.");
    return EXIT_FAILURE;
}
