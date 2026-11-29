/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

// AIDL android.hardware.gatekeeper wrapper around the QTI HIDL passthrough
// implementation (android.hardware.gatekeeper@1.0-impl-qti.so), loaded
// in-process. The response codes of both interfaces have identical values;
// the HIDL verify payload is a serialized hw_auth_token_t.

#define LOG_TAG "android.hardware.gatekeeper-service.sunfish"

#include <dlfcn.h>
#include <endian.h>
#include <string.h>

#include <aidl/android/hardware/gatekeeper/BnGatekeeper.h>
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/hardware/gatekeeper/1.0/IGatekeeper.h>
#include <gatekeeper/password_handle.h>
#include <hardware/hw_auth_token.h>

using ::aidl::android::hardware::gatekeeper::BnGatekeeper;
using ::aidl::android::hardware::gatekeeper::GatekeeperEnrollResponse;
using ::aidl::android::hardware::gatekeeper::GatekeeperVerifyResponse;
using ::aidl::android::hardware::gatekeeper::IGatekeeper;
using ::aidl::android::hardware::security::keymint::HardwareAuthenticatorType;
using ::aidl::android::hardware::security::keymint::HardwareAuthToken;
using ::android::sp;
using ::android::hardware::hidl_vec;
using HidlGatekeeper = ::android::hardware::gatekeeper::V1_0::IGatekeeper;
using ::android::hardware::gatekeeper::V1_0::GatekeeperResponse;
using ::android::hardware::gatekeeper::V1_0::GatekeeperStatusCode;

static_assert(static_cast<int32_t>(GatekeeperStatusCode::STATUS_REENROLL) ==
              IGatekeeper::STATUS_REENROLL);
static_assert(static_cast<int32_t>(GatekeeperStatusCode::STATUS_OK) == IGatekeeper::STATUS_OK);
static_assert(static_cast<int32_t>(GatekeeperStatusCode::ERROR_GENERAL_FAILURE) ==
              IGatekeeper::ERROR_GENERAL_FAILURE);
static_assert(static_cast<int32_t>(GatekeeperStatusCode::ERROR_RETRY_TIMEOUT) ==
              IGatekeeper::ERROR_RETRY_TIMEOUT);
static_assert(static_cast<int32_t>(GatekeeperStatusCode::ERROR_NOT_IMPLEMENTED) ==
              IGatekeeper::ERROR_NOT_IMPLEMENTED);

namespace {

constexpr char kHidlImplLib[] = "android.hardware.gatekeeper@1.0-impl-qti.so";

hidl_vec<uint8_t> toHidl(const std::vector<uint8_t>& v) {
    hidl_vec<uint8_t> out;
    out.setToExternal(const_cast<uint8_t*>(v.data()), v.size());
    return out;
}

ndk::ScopedAStatus fromHidl(const ::android::hardware::Return<void>& ret, const char* what) {
    if (ret.isOk()) return ndk::ScopedAStatus::ok();
    LOG(ERROR) << what << ": " << ret.description();
    return ndk::ScopedAStatus::fromServiceSpecificError(IGatekeeper::ERROR_GENERAL_FAILURE);
}

class Gatekeeper : public BnGatekeeper {
  public:
    explicit Gatekeeper(sp<HidlGatekeeper> hidl) : mHidl(std::move(hidl)) {}

    ndk::ScopedAStatus enroll(int32_t uid, const std::vector<uint8_t>& currentPasswordHandle,
                              const std::vector<uint8_t>& currentPassword,
                              const std::vector<uint8_t>& desiredPassword,
                              GatekeeperEnrollResponse* out) override {
        auto ret = mHidl->enroll(
                uid, toHidl(currentPasswordHandle), toHidl(currentPassword),
                toHidl(desiredPassword), [&](const GatekeeperResponse& rsp) {
                    out->statusCode = static_cast<int32_t>(rsp.code);
                    out->timeoutMs = static_cast<int32_t>(rsp.timeout);
                    out->secureUserId = 0;
                    out->data.assign(rsp.data.begin(), rsp.data.end());
                    if (rsp.code >= GatekeeperStatusCode::STATUS_OK) {
                        if (rsp.data.size() != sizeof(::gatekeeper::password_handle_t)) {
                            LOG(ERROR) << "enroll: password handle size " << rsp.data.size();
                            out->statusCode = IGatekeeper::ERROR_GENERAL_FAILURE;
                            return;
                        }
                        ::gatekeeper::password_handle_t handle;
                        memcpy(&handle, rsp.data.data(), sizeof(handle));
                        out->secureUserId = static_cast<int64_t>(handle.user_id);
                    }
                });
        return fromHidl(ret, "enroll");
    }

    ndk::ScopedAStatus verify(int32_t uid, int64_t challenge,
                              const std::vector<uint8_t>& enrolledPasswordHandle,
                              const std::vector<uint8_t>& providedPassword,
                              GatekeeperVerifyResponse* out) override {
        auto ret = mHidl->verify(
                uid, static_cast<uint64_t>(challenge), toHidl(enrolledPasswordHandle),
                toHidl(providedPassword), [&](const GatekeeperResponse& rsp) {
                    out->statusCode = static_cast<int32_t>(rsp.code);
                    out->timeoutMs = static_cast<int32_t>(rsp.timeout);
                    if (rsp.code < GatekeeperStatusCode::STATUS_OK) return;
                    if (rsp.data.size() != sizeof(hw_auth_token_t)) {
                        LOG(ERROR) << "verify: auth token size " << rsp.data.size();
                        out->statusCode = IGatekeeper::ERROR_GENERAL_FAILURE;
                        return;
                    }
                    hw_auth_token_t t;
                    memcpy(&t, rsp.data.data(), sizeof(t));
                    HardwareAuthToken& hat = out->hardwareAuthToken;
                    hat.challenge = static_cast<int64_t>(t.challenge);
                    hat.userId = static_cast<int64_t>(t.user_id);
                    hat.authenticatorId = static_cast<int64_t>(t.authenticator_id);
                    // authenticator_type and timestamp are big-endian in hw_auth_token_t.
                    hat.authenticatorType =
                            static_cast<HardwareAuthenticatorType>(be32toh(t.authenticator_type));
                    hat.timestamp.milliSeconds = static_cast<int64_t>(be64toh(t.timestamp));
                    hat.mac.assign(std::begin(t.hmac), std::end(t.hmac));
                });
        return fromHidl(ret, "verify");
    }

    ndk::ScopedAStatus deleteUser(int32_t uid) override {
        int32_t code = IGatekeeper::ERROR_GENERAL_FAILURE;
        auto ret = mHidl->deleteUser(
                uid, [&](const GatekeeperResponse& rsp) { code = static_cast<int32_t>(rsp.code); });
        return finish(ret, code, "deleteUser");
    }

    ndk::ScopedAStatus deleteAllUsers() override {
        int32_t code = IGatekeeper::ERROR_GENERAL_FAILURE;
        auto ret = mHidl->deleteAllUsers(
                [&](const GatekeeperResponse& rsp) { code = static_cast<int32_t>(rsp.code); });
        return finish(ret, code, "deleteAllUsers");
    }

  private:
    static ndk::ScopedAStatus finish(const ::android::hardware::Return<void>& ret, int32_t code,
                                     const char* what) {
        if (!ret.isOk()) return fromHidl(ret, what);
        if (code >= IGatekeeper::STATUS_OK) return ndk::ScopedAStatus::ok();
        return ndk::ScopedAStatus::fromServiceSpecificError(code);
    }

    const sp<HidlGatekeeper> mHidl;
};

sp<HidlGatekeeper> loadHidlImpl() {
    void* handle = dlopen(kHidlImplLib, RTLD_NOW);
    if (handle == nullptr) {
        LOG(FATAL) << "dlopen " << kHidlImplLib << ": " << dlerror();
    }
    using FetchFn = HidlGatekeeper* (*)(const char*);
    auto fetch = reinterpret_cast<FetchFn>(dlsym(handle, "HIDL_FETCH_IGatekeeper"));
    if (fetch == nullptr) {
        LOG(FATAL) << "HIDL_FETCH_IGatekeeper missing in " << kHidlImplLib;
    }
    sp<HidlGatekeeper> hidl = fetch("default");
    if (hidl == nullptr) {
        LOG(FATAL) << "HIDL_FETCH_IGatekeeper(default) returned null";
    }
    return hidl;
}

}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);

    auto gatekeeper = ndk::SharedRefBase::make<Gatekeeper>(loadHidlImpl());
    const std::string instance = std::string() + IGatekeeper::descriptor + "/default";
    if (AServiceManager_addService(gatekeeper->asBinder().get(), instance.c_str()) != STATUS_OK) {
        LOG(FATAL) << "Could not register " << instance;
    }

    LOG(INFO) << instance << " ready";
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // should not be reached
}
