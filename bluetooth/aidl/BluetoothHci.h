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

#pragma once

#include <aidl/android/hardware/bluetooth/BnBluetoothHci.h>
#include <aidl/android/hardware/bluetooth/IBluetoothHciCallbacks.h>
#include <android/binder_auto_utils.h>
#include <android/hardware/bluetooth/1.0/IBluetoothHci.h>

#include <mutex>

namespace aidl::android::hardware::bluetooth::impl {

using HidlHci = ::android::hardware::bluetooth::V1_0::IBluetoothHci;

class BluetoothHci : public BnBluetoothHci {
  public:
    BluetoothHci();

    ndk::ScopedAStatus initialize(const std::shared_ptr<IBluetoothHciCallbacks>& cb) override;
    ndk::ScopedAStatus sendHciCommand(const std::vector<uint8_t>& packet) override;
    ndk::ScopedAStatus sendAclData(const std::vector<uint8_t>& packet) override;
    ndk::ScopedAStatus sendScoData(const std::vector<uint8_t>& packet) override;
    ndk::ScopedAStatus sendIsoData(const std::vector<uint8_t>& packet) override;
    ndk::ScopedAStatus close() override;

  private:
    static void onClientDied(void* cookie);

    ::android::sp<HidlHci> mHci;
    ndk::ScopedAIBinder_DeathRecipient mDeathRecipient;
    std::mutex mLock;
    std::shared_ptr<IBluetoothHciCallbacks> mClient;  // set while initialized
};

}  // namespace aidl::android::hardware::bluetooth::impl
