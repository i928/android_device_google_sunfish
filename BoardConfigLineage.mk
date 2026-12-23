#
# Copyright (C) 2020-2021 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# Kernel
BOARD_KERNEL_IMAGE_NAME := Image.lz4
include device/google/sunfish/sunfish-kernel.mk
ifeq ($(SUNFISH_KERNEL),4.19)
TARGET_KERNEL_CONFIG := vendor/sm8150-perf_defconfig vendor/sunfish.config
TARGET_KERNEL_SOURCE := kernel/google/msm-4.19
# Userspace (and the vendor blobs) stay on the msm-4.14 UAPI headers.
TARGET_KERNEL_HEADERS_SOURCE := kernel/google/msm-4.14
# boot.img: the one sdmmagpie base dtb. dtbo.img: see dtbo-4.19.cfg.
TARGET_DTB_LIST_WILDCARD := google/sdmmagpie-sunfish
BOARD_KERNEL_SEPARATED_DTBO := true
BOARD_DTBO_CFG := device/google/sunfish/dtbo-4.19.cfg
else
TARGET_KERNEL_CONFIG := sunfish_defconfig
TARGET_KERNEL_SOURCE := kernel/google/msm-4.14
endif

# SUNFISH_KERNEL_DEBUG=<variant> builds the kernel with the options of
# $(TARGET_KERNEL_SOURCE)/build.config.sunfish_<variant> (kasan, khwasan,
# debug_hang, debug_locking, debug_memory, debug_memory_accounting, debug_api,
# no-cfi, performance). Those files are for Google's build/build.sh, which the
# ROM build never reads; kernel-debug/buildconfig2frag.py turns their
# scripts/config options into a fragment in out/, merged after sunfish_defconfig.
# Generated at kati time, so it always matches the kernel branch checked out.
# Most variants turn LTO/CFI off; flash the matching vendor.img (autorun does).
# Debug kernels are slow: never use one for timing.
#   SUNFISH_KERNEL_DEBUG=kasan m bootimage vendorimage
ifneq ($(SUNFISH_KERNEL_DEBUG),)
SUNFISH_KDEBUG_FRAG := $(OUT_DIR)/sunfish-kernel-debug/$(SUNFISH_KERNEL_DEBUG).config
_kdebug := $(shell mkdir -p $(dir $(SUNFISH_KDEBUG_FRAG)) && \
    python3 device/google/sunfish/kernel-debug/buildconfig2frag.py \
    $(TARGET_KERNEL_SOURCE)/build.config.sunfish_$(SUNFISH_KERNEL_DEBUG) $(SUNFISH_KDEBUG_FRAG))
ifeq ($(filter ok,$(_kdebug)),)
$(error SUNFISH_KERNEL_DEBUG=$(SUNFISH_KERNEL_DEBUG): $(_kdebug))
endif
# $(warning), not $(info): Soong parses the board config stdout as KEY=value lines
$(warning SUNFISH_KERNEL_DEBUG -> kernel fragment $(SUNFISH_KDEBUG_FRAG), $(_kdebug))
TARGET_KERNEL_CONFIG_EXT += $(SUNFISH_KDEBUG_FRAG)
ifneq ($(SUNFISH_KDEBUG_SURVEY),0)
TARGET_KERNEL_CONFIG_EXT += device/google/sunfish/kernel-debug/survey.config
endif
ifneq ($(filter kasan khwasan,$(SUNFISH_KERNEL_DEBUG)),)
TARGET_KERNEL_CONFIG_EXT += device/google/sunfish/kernel-debug/kasan-nokfence.config
endif
ifeq ($(SUNFISH_KERNEL_DEBUG),debug_api)
# arm64 preallocates 4096 DMA-API entries; they run out ~17 s into boot and
# DMA-API debugging then turns itself off.
BOARD_KERNEL_CMDLINE += dma_debug_entries=262144
endif
endif


# KernelSU-Next takes its version name from `git describe --tags`, but repo
# sync fetches no tags, so the manager showed v0.0.0. Pin the name.
TARGET_KERNEL_ADDITIONAL_FLAGS += KSU_VERSION_TAG_OVERRIDE=v3.4.1

# Kernel Clang: Clang 23 (r614150), the same kernel toolchain as crosshatch and
# the Evolution X sunfish build. It lives in prebuilts/clang/kernel (not the
# platform prebuilts/clang/host). Unset both lines for the LineageOS default.
TARGET_KERNEL_CLANG_VERSION := r614150
TARGET_KERNEL_CLANG_PATH := $(abspath .)/prebuilts/clang/kernel/$(HOST_PREBUILT_TAG)/clang-$(TARGET_KERNEL_CLANG_VERSION)
ifeq ($(SUNFISH_KERNEL),4.19)
# Same setup as crosshatch's and coral's msm-4.19 builds: ld.lld for the LTO
# link, no LLVM_IAS.
TARGET_KERNEL_LLVM_BINUTILS := false
TARGET_KERNEL_ADDITIONAL_FLAGS += \
    LD=$(TARGET_KERNEL_CLANG_PATH)/bin/ld.lld \
    DTC_OVERLAY_TEST_EXT=$(abspath .)/prebuilts/misc/linux-x86/libufdt/ufdt_apply_overlay
endif
TARGET_NEEDS_DTBOIMAGE := true

# Partitions
AB_OTA_PARTITIONS += \
    vendor
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := erofs

# Reserve space for gapps install
-include vendor/lineage/config/BoardConfigReservedSize.mk

# SELinux
BOARD_SEPOLICY_DIRS += device/google/sunfish/sepolicy-lineage/dynamic
BOARD_SEPOLICY_DIRS += device/google/sunfish/sepolicy-lineage/vendor
# prebuilts/extra-apps is untracked local content (see device.mk); skip its
# sepolicy when a freshly synced tree does not have it. Its file_contexts labels
# /product/app, so it belongs to the product policy: Android 17's Treble
# labeling check rejects vendor file_contexts that label platform partitions.
ifneq ($(wildcard device/google/sunfish/prebuilts/extra-apps/sepolicy/file_contexts),)
PRODUCT_PRIVATE_SEPOLICY_DIRS += device/google/sunfish/prebuilts/extra-apps/sepolicy
endif

# Verified Boot
ifneq ($(WITH_AVB),true)
BOARD_AVB_MAKE_VBMETA_IMAGE_ARGS += --flags 3
endif

include vendor/google/sunfish/BoardConfigVendor.mk

# libksud.so is shipped via PRODUCT_COPY_FILES in device.mk (see comment
# there for why) -- this flag is what actually permits an ELF binary
# through that mechanism; it's board-scoped and silently ignored if set
# from a product .mk like device.mk instead.
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true

# PRODUCT_COPY_FILES's copy-one-file rule uses plain `cp` (no -p), which
# drops the source file's executable bit regardless of what it was, and the
# app execs this file directly as a subprocess. Force it via a separate
# stamp file (referencing $(PRODUCT_OUT) as a rule prerequisite from
# device.mk hits a "||PRODUCT-PATH-PH||" placeholder-substitution bug --
# PRODUCT_OUT isn't fully resolved yet at product-config-parse time;
# BoardConfigLineage.mk runs later and is fine).
# Same condition as the libksud.so PRODUCT_COPY_FILES in device.mk: without
# the app there is no copied file, so no rule may depend on it. When absent,
# libksud_chmod_stamp stays empty and the droidcore line below is a no-op.
# Board config cannot see device.mk's app list, so repeat its decision: the app
# ships unless a release build past the transition leaves it out of release.txt.
SUNFISH_KSU_APP := $(wildcard device/google/sunfish/prebuilts/extra-apps/prebuilt/KernelSUNext.apk)
ifeq ($(SUNFISH_RELEASE)$(or $(SUNFISH_RELEASE_TRANSITION),1),10)
ifeq ($(filter KernelSUNext,$(shell sed -e 's/#.*//' device/google/sunfish/release.txt 2>/dev/null)),)
SUNFISH_KSU_APP :=
endif
endif
ifneq ($(SUNFISH_KSU_APP),)
libksud_chmod_stamp := $(OUT_DIR)/libksud_chmod.stamp
$(libksud_chmod_stamp): $(PRODUCT_OUT)/$(TARGET_COPY_OUT_PRODUCT)/app/KernelSUNext/lib/arm64/libksud.so
	chmod 755 $<
	touch $@
endif
droidcore: $(libksud_chmod_stamp)
