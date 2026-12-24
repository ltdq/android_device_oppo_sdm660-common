# SPDX-License-Identifier: Apache-2.0

# The MCT shim is shared, but its stats library comes from the selected
# product's vendor namespace. Resolve it in Make after Soong exports that product.
LOCAL_PATH := $(call my-dir)

ifneq ($(filter R11 R11s,$(TARGET_DEVICE)),)
include $(CLEAR_VARS)
LOCAL_MODULE := libmmcamera2_mct_shimlayer
LOCAL_MODULE_CLASS := SHARED_LIBRARIES
LOCAL_MODULE_SUFFIX := .so
LOCAL_MULTILIB := 32
LOCAL_VENDOR_MODULE := true
LOCAL_PREBUILT_MODULE_FILE := vendor/oppo/sdm660-common/proprietary/vendor/lib/$(LOCAL_MODULE).so
LOCAL_STRIP_MODULE := false
LOCAL_SHARED_LIBRARIES := \
    libcutils \
    libmmcamera2_iface_modules \
    libmmcamera2_imglib_modules \
    libmmcamera2_isp_modules \
    libmmcamera2_mct \
    libmmcamera2_pproc_modules \
    libmmcamera2_sensor_modules \
    libmmcamera2_stats_modules \
    libmmcamera_dbg \
    libmmcamera_thread_services
include $(BUILD_PREBUILT)
endif
