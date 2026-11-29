/*
 * Copyright (C) 2026 The LineageOS Project
 * Based on hardware/st/secure_element/1.0 (Copyright (C) 2018 ST Microelectronics S.A.)
 *
 * SPDX-License-Identifier: Apache-2.0
 */

// AIDL android.hardware.secure_element service for the ST54J eSE (eSE1),
// a port of the ST HIDL 1.0 service onto the same ese_spi_st driver.

#define LOG_TAG "android.hardware.secure_element-service.sunfish"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include <mutex>

#include <aidl/android/hardware/secure_element/BnSecureElement.h>
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "StEseApi.h"

using ::aidl::android::hardware::secure_element::BnSecureElement;
using ::aidl::android::hardware::secure_element::ISecureElement;
using ::aidl::android::hardware::secure_element::ISecureElementCallback;
using ::aidl::android::hardware::secure_element::LogicalChannelResponse;
using ndk::ScopedAStatus;

namespace {

constexpr int kMaxLogicalChannels = 4;
constexpr size_t kMinApduLength = 4;
constexpr uint8_t kBasicChannel = 0;
constexpr int kSuccess = 0;

#if defined(ST_LIB_32)
constexpr char kPreprocessLib[] = "/vendor/lib/libstpreprocess.so";
#else
constexpr char kPreprocessLib[] = "/vendor/lib64/libstpreprocess.so";
#endif

typedef int (*STEsePreProcess)(void);
typedef int (*STAram_init)(void);
typedef int (*StAram_Transceive)(StEse_data*, StEse_data*);

ScopedAStatus seError(int code) {
    return ScopedAStatus::fromServiceSpecificError(code);
}

// RAII holder for the malloc'd buffers the ST driver hands back.
struct Apdu {
    StEse_data cmd{};
    StEse_data rsp{};
    ~Apdu() {
        free(cmd.p_data);
        free(rsp.p_data);
    }
    bool set(const std::vector<uint8_t>& data) {
        cmd.len = data.size();
        cmd.p_data = static_cast<uint8_t*>(malloc(data.size()));
        if (cmd.p_data == nullptr) return false;
        memcpy(cmd.p_data, data.data(), data.size());
        return true;
    }
    // Status word, or 0 when the response is too short to carry one.
    uint16_t sw() const {
        if (rsp.p_data == nullptr || rsp.len < 2) return 0;
        return (rsp.p_data[rsp.len - 2] << 8) | rsp.p_data[rsp.len - 1];
    }
    std::vector<uint8_t> response() const {
        if (rsp.p_data == nullptr || rsp.len <= 0) return {};
        return {rsp.p_data, rsp.p_data + rsp.len};
    }
};

std::vector<uint8_t> selectApdu(uint8_t channel, const std::vector<uint8_t>& aid, uint8_t p2) {
    std::vector<uint8_t> apdu = {channel, 0xA4, 0x04, p2, static_cast<uint8_t>(aid.size())};
    apdu.insert(apdu.end(), aid.begin(), aid.end());
    apdu.push_back(0x00);  // Le
    return apdu;
}

class SecureElement : public BnSecureElement {
  public:
    SecureElement() : mDeathRecipient(AIBinder_DeathRecipient_new(onClientDied)) {}

    ScopedAStatus init(const std::shared_ptr<ISecureElementCallback>& callback) override {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        LOG(DEBUG) << __func__;
        if (callback == nullptr) return seError(ISecureElement::FAILED);

        if (mCallback != nullptr) {
            AIBinder_unlinkToDeath(mCallback->asBinder().get(), mDeathRecipient.get(), this);
        }
        mCallback = callback;
        mAramChannel = 0;
        if (AIBinder_linkToDeath(mCallback->asBinder().get(), mDeathRecipient.get(), this) !=
            STATUS_OK) {
            LOG(ERROR) << "Failed to register death notification";
        }

        if (StEseApi_isOpen()) {
            mCallback->onStateChange(true, "already initialized");
            return ScopedAStatus::ok();
        }

        loadAram();
        ESESTATUS status = halInit();
        mCallback->onStateChange(status == ESESTATUS_SUCCESS,
                                 status == ESESTATUS_SUCCESS ? "initialized" : "init failed");
        return ScopedAStatus::ok();
    }

    ScopedAStatus getAtr(std::vector<uint8_t>* aidl_return) override {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        aidl_return->clear();
        // Same as the ST HIDL service: the first byte holds the length and
        // is part of the returned buffer.
        uint8_t* atr = StEse_getAtr();
        if (atr != nullptr && *atr != 0) {
            aidl_return->assign(atr, atr + *atr);
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus isCardPresent(bool* aidl_return) override {
        *aidl_return = true;
        return ScopedAStatus::ok();
    }

    ScopedAStatus transmit(const std::vector<uint8_t>& data,
                           std::vector<uint8_t>* aidl_return) override {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        aidl_return->clear();
        ESESTATUS status = ESESTATUS_FAILED;
        Apdu apdu;
        if (data.size() >= kMinApduLength && apdu.set(data)) {
            if (mAramChannel && (data[0] & 0x03) == mAramChannel && mAramTransceive) {
                status = static_cast<ESESTATUS>(mAramTransceive(&apdu.cmd, &apdu.rsp));
            } else {
                status = StEse_Transceive(&apdu.cmd, &apdu.rsp);
            }
        }
        if (status != ESESTATUS_SUCCESS) {
            LOG(ERROR) << "transmit failed";
            resetSeLocked();
            return ScopedAStatus::ok();  // empty response = transmit error
        }
        *aidl_return = apdu.response();
        return ScopedAStatus::ok();
    }

    ScopedAStatus openLogicalChannel(const std::vector<uint8_t>& aid, int8_t p2,
                                     LogicalChannelResponse* aidl_return) override {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        static const std::vector<uint8_t> kAraMAid = {0xA0, 0x00, 0x00, 0x01, 0x51,
                                                      0x41, 0x43, 0x4C, 0x00};
        LOG(DEBUG) << __func__;
        mOpenProcessing = true;
        int status = openLogicalChannelLocked(aid, static_cast<uint8_t>(p2), kAraMAid,
                                              aidl_return);
        mOpenProcessing = false;
        return status == kSuccess ? ScopedAStatus::ok() : seError(status);
    }

    ScopedAStatus openBasicChannel(const std::vector<uint8_t>& aid, int8_t p2,
                                   std::vector<uint8_t>* aidl_return) override {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        LOG(DEBUG) << __func__;
        mOpenProcessing = true;
        int status = openBasicChannelLocked(aid, static_cast<uint8_t>(p2), aidl_return);
        mOpenProcessing = false;
        return status == kSuccess ? ScopedAStatus::ok() : seError(status);
    }

    ScopedAStatus closeChannel(int8_t channelNumber) override {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        int status = closeChannelLocked(static_cast<uint8_t>(channelNumber));
        return status == kSuccess ? ScopedAStatus::ok() : seError(status);
    }

    ScopedAStatus reset() override {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        LOG(INFO) << __func__;
        return resetSeLocked() ? ScopedAStatus::ok() : seError(ISecureElement::FAILED);
    }

  private:
    static void onClientDied(void* cookie) {
        auto* self = static_cast<SecureElement*>(cookie);
        std::lock_guard<std::recursive_mutex> lock(self->mLock);
        LOG(ERROR) << "client died";
        self->mAramChannel = 0;
        if (self->halDeInit() != kSuccess) LOG(ERROR) << "halDeInit failed";
        self->mCallback = nullptr;
    }

    void loadAram() {
        if (mAramLoaded) return;
        mAramLoaded = true;
        void* lib = dlopen(kPreprocessLib, RTLD_NOW);
        if (lib == nullptr) return;
        auto fnInit = reinterpret_cast<STAram_init>(dlsym(lib, "STAram_init"));
        if (fnInit == nullptr) return;
        if (fnInit() == ESESTATUS_SUCCESS) {
            mAramTransceive = reinterpret_cast<StAram_Transceive>(dlsym(lib, "StAram_Transceive"));
        } else {
            LOG(ERROR) << "STAram_init failed";
        }
    }

    ESESTATUS halInit() {
        mAramChannel = 0;
        ESESTATUS status = StEse_init();
        if (status != ESESTATUS_SUCCESS) LOG(ERROR) << "StEse_init failed";
        return status;
    }

    int halDeInit() {
        if (StEse_close() != ESESTATUS_SUCCESS) return ISecureElement::FAILED;
        clearChannels();
        return kSuccess;
    }

    void clearChannels() {
        for (bool& open : mOpenedChannels) open = false;
        mOpenedChannelCount = 0;
    }

    void notify(bool connected, const char* reason) {
        if (mCallback != nullptr) mCallback->onStateChange(connected, reason);
    }

    bool resetSeLocked() {
        if (!StEseApi_isOpen() && halInit() != ESESTATUS_SUCCESS) return false;
        notify(false, "reset");
        if (StEse_Reset() != ESESTATUS_SUCCESS) {
            LOG(ERROR) << "StEse_Reset failed";
            return false;
        }
        clearChannels();
        notify(true, "reset done");
        return true;
    }

    bool ensureInit() { return StEseApi_isOpen() || halInit() == ESESTATUS_SUCCESS; }

    int openLogicalChannelLocked(const std::vector<uint8_t>& aid, uint8_t p2,
                                 const std::vector<uint8_t>& araMAid,
                                 LogicalChannelResponse* out) {
        if (aid.size() > 16) return ISecureElement::FAILED;
        if (!ensureInit()) return ISecureElement::IOERROR;

        uint8_t channel;
        {
            Apdu manage;
            if (!manage.set({0x00, 0x70, 0x00, 0x00, 0x01})) return ISecureElement::FAILED;
            if (StEse_Transceive(&manage.cmd, &manage.rsp) != ESESTATUS_SUCCESS) {
                resetSeLocked();
                return ISecureElement::IOERROR;
            }
            uint16_t sw = manage.sw();
            if (sw == 0x6A81) return ISecureElement::CHANNEL_NOT_AVAILABLE;
            if (sw == 0x6E00 || sw == 0x6D00) return ISecureElement::UNSUPPORTED_OPERATION;
            if (sw != 0x9000 || manage.rsp.len < 3 ||
                manage.rsp.p_data[0] >= kMaxLogicalChannels) {
                return ISecureElement::FAILED;
            }
            channel = manage.rsp.p_data[0];
        }
        mOpenedChannelCount++;
        mOpenedChannels[channel] = true;
        if (aid == araMAid) {
            mAramChannel = channel;
        } else if (mAramChannel == channel) {
            mAramChannel = 0;
        }

        int status = ISecureElement::FAILED;
        Apdu select;
        if (select.set(selectApdu(channel, aid, p2))) {
            ESESTATUS st = (mAramTransceive && mAramChannel == channel)
                                   ? static_cast<ESESTATUS>(
                                             mAramTransceive(&select.cmd, &select.rsp))
                                   : StEse_Transceive(&select.cmd, &select.rsp);
            if (st != ESESTATUS_SUCCESS) {
                status = ISecureElement::IOERROR;
            } else {
                uint16_t sw = select.sw();
                if (sw == 0x9000) {
                    out->channelNumber = static_cast<int8_t>(channel);
                    out->selectResponse = select.response();
                    status = kSuccess;
                } else if (sw == 0x6A82) {
                    status = ISecureElement::NO_SUCH_ELEMENT_ERROR;
                } else if (sw == 0x6A86) {
                    status = ISecureElement::UNSUPPORTED_OPERATION;
                }
            }
        }
        if (status == ISecureElement::IOERROR) {
            resetSeLocked();
        } else if (status != kSuccess) {
            LOG(ERROR) << "select failed, closing channel " << int(channel);
            closeChannelLocked(channel);
        }
        return status;
    }

    int openBasicChannelLocked(const std::vector<uint8_t>& aid, uint8_t p2,
                               std::vector<uint8_t>* out) {
        if (aid.size() > 16) return ISecureElement::FAILED;
        if (!ensureInit()) return ISecureElement::IOERROR;

        int status = ISecureElement::FAILED;
        Apdu select;
        if (select.set(selectApdu(kBasicChannel, aid, p2))) {
            if (StEse_Transceive(&select.cmd, &select.rsp) != ESESTATUS_SUCCESS) {
                status = ISecureElement::IOERROR;
            } else {
                uint16_t sw = select.sw();
                if (sw == 0x9000) {
                    *out = select.response();
                    if (!mOpenedChannels[kBasicChannel]) {
                        mOpenedChannels[kBasicChannel] = true;
                        mOpenedChannelCount++;
                    }
                    status = kSuccess;
                } else if (sw == 0x6A82) {
                    status = ISecureElement::NO_SUCH_ELEMENT_ERROR;
                } else if (sw == 0x6A86) {
                    status = ISecureElement::UNSUPPORTED_OPERATION;
                }
            }
        }
        if (status == ISecureElement::IOERROR) resetSeLocked();
        if (status != kSuccess && mOpenedChannels[kBasicChannel]) {
            if (closeChannelLocked(kBasicChannel) != kSuccess) LOG(ERROR) << "closeChannel failed";
        }
        return status;
    }

    int closeChannelLocked(uint8_t channel) {
        LOG(DEBUG) << __func__ << " " << int(channel);
        if (channel >= kMaxLogicalChannels || !mOpenedChannels[channel]) {
            LOG(ERROR) << "invalid channel " << int(channel);
            return ISecureElement::FAILED;
        }
        int status = ISecureElement::FAILED;
        if (channel > kBasicChannel) {
            if (channel == mAramChannel) mAramChannel = 0;
            Apdu close;
            if (close.set({channel, 0x70, 0x80, channel, 0x00}) &&
                StEse_Transceive(&close.cmd, &close.rsp) == ESESTATUS_SUCCESS &&
                close.sw() == 0x9000) {
                status = kSuccess;
            }
        }
        if (channel == kBasicChannel || status == kSuccess) {
            mOpenedChannels[channel] = false;
            mOpenedChannelCount--;
            // Close the SE when nothing is open any more.
            status = (mOpenedChannelCount == 0 && !mOpenProcessing) ? halDeInit() : kSuccess;
        }
        return status;
    }

    // Recursive: the client calls back into the HAL from inside onStateChange()
    // (binder nested transaction on this same thread).
    std::recursive_mutex mLock;
    ndk::ScopedAIBinder_DeathRecipient mDeathRecipient;
    std::shared_ptr<ISecureElementCallback> mCallback;
    bool mOpenedChannels[kMaxLogicalChannels] = {};
    int mOpenedChannelCount = 0;
    bool mOpenProcessing = false;
    int mAramChannel = 0;
    bool mAramLoaded = false;
    StAram_Transceive mAramTransceive = nullptr;
};

}  // namespace

int main() {
    LOG(INFO) << "Secure Element AIDL HAL (ST eSE1) starting";

    void* lib = dlopen(kPreprocessLib, RTLD_NOW);
    if (lib != nullptr) {
        auto fn = reinterpret_cast<STEsePreProcess>(dlsym(lib, "pre_process"));
        if (fn != nullptr) LOG(DEBUG) << "pre_process result=" << fn();
    }

    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto se = ndk::SharedRefBase::make<SecureElement>();
    const std::string instance = std::string() + ISecureElement::descriptor + "/eSE1";
    if (AServiceManager_addService(se->asBinder().get(), instance.c_str()) != STATUS_OK) {
        LOG(FATAL) << "Could not register " << instance;
    }
    LOG(INFO) << instance << " ready";
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // should not be reached
}
