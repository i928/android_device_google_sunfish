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

// AIDL android.hardware.bluetooth IBluetoothHci on top of the vendor's
// passthrough HIDL implementation (android.hardware.bluetooth@1.0-impl-qti.so),
// loaded in-process the same way the HIDL service did.

#define LOG_TAG "android.hardware.bluetooth-service.sunfish"

#include "BluetoothHci.h"

#include <android-base/logging.h>
#include <dlfcn.h>

namespace aidl::android::hardware::bluetooth::impl {

using AidlCallbacks = ::aidl::android::hardware::bluetooth::IBluetoothHciCallbacks;
using AidlStatus = ::aidl::android::hardware::bluetooth::Status;
using HidlStatus = ::android::hardware::bluetooth::V1_0::Status;
using ::android::hardware::hidl_vec;
using ::android::hardware::Return;
using ::android::hardware::Void;

static constexpr char kHidlImplLib[] = "android.hardware.bluetooth@1.0-impl-qti.so";

namespace {

AidlStatus toAidl(HidlStatus status) {
    switch (status) {
        case HidlStatus::SUCCESS:
            return AidlStatus::SUCCESS;
        case HidlStatus::TRANSPORT_ERROR:
            return AidlStatus::UNABLE_TO_OPEN_INTERFACE;
        case HidlStatus::INITIALIZATION_ERROR:
            return AidlStatus::HARDWARE_INITIALIZATION_ERROR;
        default:
            return AidlStatus::UNKNOWN;
    }
}

hidl_vec<uint8_t> toHidl(const std::vector<uint8_t>& v) {
    hidl_vec<uint8_t> out;
    out.setToExternal(const_cast<uint8_t*>(v.data()), v.size());  // no copy; v outlives the call
    return out;
}

// HIDL callbacks from the vendor implementation -> AIDL callbacks to the stack.
class HidlCallbacks : public ::android::hardware::bluetooth::V1_0::IBluetoothHciCallbacks {
  public:
    explicit HidlCallbacks(std::shared_ptr<AidlCallbacks> cb) : mCb(std::move(cb)) {}

    Return<void> initializationComplete(HidlStatus status) override {
        LOG(INFO) << "initializationComplete " << static_cast<int>(status);
        mCb->initializationComplete(toAidl(status));
        return Void();
    }
    Return<void> hciEventReceived(const hidl_vec<uint8_t>& event) override {
        mCb->hciEventReceived(event);
        return Void();
    }
    Return<void> aclDataReceived(const hidl_vec<uint8_t>& data) override {
        mCb->aclDataReceived(data);
        return Void();
    }
    Return<void> scoDataReceived(const hidl_vec<uint8_t>& data) override {
        mCb->scoDataReceived(data);
        return Void();
    }

  private:
    const std::shared_ptr<AidlCallbacks> mCb;
};

}  // namespace

BluetoothHci::BluetoothHci()
    : mDeathRecipient(AIBinder_DeathRecipient_new(&BluetoothHci::onClientDied)) {
    void* handle = dlopen(kHidlImplLib, RTLD_NOW);
    if (handle == nullptr) {
        LOG(FATAL) << "dlopen " << kHidlImplLib << ": " << dlerror();
    }
    using FetchFn = HidlHci* (*)(const char*);
    auto fetch = reinterpret_cast<FetchFn>(dlsym(handle, "HIDL_FETCH_IBluetoothHci"));
    if (fetch == nullptr) {
        LOG(FATAL) << "HIDL_FETCH_IBluetoothHci missing in " << kHidlImplLib;
    }
    mHci = fetch("default");
    if (mHci == nullptr) {
        LOG(FATAL) << "HIDL_FETCH_IBluetoothHci returned null";
    }
}

void BluetoothHci::onClientDied(void* cookie) {
    auto* self = static_cast<BluetoothHci*>(cookie);
    std::lock_guard<std::mutex> lock(self->mLock);
    if (self->mClient == nullptr) return;
    LOG(WARNING) << "Bluetooth stack died, closing the HCI";
    self->mClient = nullptr;  // the death link is gone with the binder
    self->mHci->close();
}

ndk::ScopedAStatus BluetoothHci::initialize(const std::shared_ptr<IBluetoothHciCallbacks>& cb) {
    if (cb == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);
    }
    std::lock_guard<std::mutex> lock(mLock);
    if (mClient != nullptr) {
        LOG(WARNING) << "initialize: already initialized";
        cb->initializationComplete(Status::ALREADY_INITIALIZED);
        return ndk::ScopedAStatus::ok();
    }
    mClient = cb;
    AIBinder_linkToDeath(cb->asBinder().get(), mDeathRecipient.get(), this);
    auto ret = mHci->initialize(new HidlCallbacks(cb));
    if (!ret.isOk()) {
        LOG(ERROR) << "HIDL initialize failed: " << ret.description();
        cb->initializationComplete(Status::UNABLE_TO_OPEN_INTERFACE);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus BluetoothHci::sendHciCommand(const std::vector<uint8_t>& packet) {
    mHci->sendHciCommand(toHidl(packet));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus BluetoothHci::sendAclData(const std::vector<uint8_t>& packet) {
    mHci->sendAclData(toHidl(packet));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus BluetoothHci::sendScoData(const std::vector<uint8_t>& packet) {
    mHci->sendScoData(toHidl(packet));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus BluetoothHci::sendIsoData(const std::vector<uint8_t>& /*packet*/) {
    // HIDL 1.0 has no ISO channel (no LE Audio on this controller/implementation).
    LOG(ERROR) << "sendIsoData: not supported";
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus BluetoothHci::close() {
    std::lock_guard<std::mutex> lock(mLock);
    if (mClient == nullptr) {
        LOG(INFO) << "close: not initialized";
        return ndk::ScopedAStatus::ok();
    }
    AIBinder_unlinkToDeath(mClient->asBinder().get(), mDeathRecipient.get(), this);
    mClient = nullptr;
    mHci->close();
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::bluetooth::impl
