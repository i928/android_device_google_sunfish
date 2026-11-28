/*
 * Copyright (C) 2018 The Android Open Source Project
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


#pragma once

#include <aidl/android/hardware/usb/gadget/BnUsbGadget.h>
#include <aidl/android/hardware/usb/gadget/GadgetFunction.h>
#include <aidl/android/hardware/usb/gadget/IUsbGadgetCallback.h>
#include <android-base/file.h>
#include <android-base/properties.h>
#include <pixelusb/UsbGadgetAidlCommon.h>
#include <utils/Log.h>

#include <mutex>
#include <string>

namespace aidl {
namespace android {
namespace hardware {
namespace usb {
namespace gadget {

using ::android::hardware::google::pixel::usb::MonitorFfs;

constexpr char kGadgetName[] = "a600000.dwc3";
constexpr char kUdcSpeedPath[] = "/sys/class/udc/a600000.dwc3/current_speed";

struct UsbGadget : public BnUsbGadget {
    UsbGadget();

    ndk::ScopedAStatus setCurrentUsbFunctions(int64_t functions,
                                              const std::shared_ptr<IUsbGadgetCallback>& callback,
                                              int64_t timeoutMs, int64_t transactionId) override;

    ndk::ScopedAStatus getCurrentUsbFunctions(const std::shared_ptr<IUsbGadgetCallback>& callback,
                                              int64_t transactionId) override;

    ndk::ScopedAStatus reset(const std::shared_ptr<IUsbGadgetCallback>& callback,
                             int64_t transactionId) override;

    ndk::ScopedAStatus getUsbSpeed(const std::shared_ptr<IUsbGadgetCallback>& callback,
                                   int64_t transactionId) override;

    // Makes sure that only one request is processed at a time.
    std::mutex mLockSetCurrentFunction;
    uint64_t mCurrentUsbFunctions = GadgetFunction::NONE;
    bool mCurrentUsbFunctionsApplied = false;

  private:
    Status tearDownGadget();
    Status setupFunctions(uint64_t functions, const std::shared_ptr<IUsbGadgetCallback>& callback,
                          int64_t timeoutMs, int64_t transactionId);
};

}  // namespace gadget
}  // namespace usb
}  // namespace hardware
}  // namespace android
}  // namespace aidl
