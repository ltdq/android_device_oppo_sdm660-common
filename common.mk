# SPDX-License-Identifier: Apache-2.0

COMMON_PATH := device/oppo/sdm660-common
VENDOR_PATH := vendor/oppo/sdm660-common

PRODUCT_SOONG_NAMESPACES += $(COMMON_PATH)
PRODUCT_SHIPPING_API_LEVEL := 25
PRODUCT_USE_DYNAMIC_PARTITIONS := false
DEVICE_PACKAGE_OVERLAYS += $(COMMON_PATH)/overlay

$(call inherit-product, frameworks/native/build/phone-xhdpi-4096-dalvik-heap.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)

# Init and storage
PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/fstab.qcom:$(TARGET_COPY_OUT_RAMDISK)/fstab.qcom \
    $(COMMON_PATH)/init/fstab.qcom:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.qcom \
    $(COMMON_PATH)/init/init.qcom.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.qcom.rc \
    $(COMMON_PATH)/init/ueventd.rc:$(TARGET_COPY_OUT_VENDOR)/etc/ueventd.rc

# Firmware mount points
PRODUCT_PACKAGES += \
    vendor_bt_firmware_mountpoint \
    vendor_dsp_mountpoint \
    vendor_firmware_mnt_mountpoint

# ION
$(call soong_config_set_bool,libion,legacy_impl,true)
PRODUCT_PACKAGES += libion.vendor:32 libion.vendor:64

# Audio
PRODUCT_PACKAGES += \
    android.hardware.audio.service \
    android.hardware.audio@7.1-impl \
    android.hardware.audio.effect@7.0-impl \
    audio.primary.sdm660 \
    audio.r_submix.default \
    audio.usb.default

$(call inherit-product, frameworks/av/services/audiopolicy/audio_policy_config_vendor_1.mk)

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/configs/audio/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    $(COMMON_PATH)/init/init.audio.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.audio.rc

# The product identity and CAF audio HAL both use ro.boot.product.vendor.sku.
OPPO_SKUS := $(basename $(notdir $(wildcard $(DEVICE_PATH)/configs/sku/*.prop)))
PRODUCT_COPY_FILES += $(foreach sku,$(OPPO_SKUS), \
    $(DEVICE_PATH)/configs/sku/$(sku).prop:$(TARGET_COPY_OUT_PRODUCT)/etc/sku/$(sku).prop \
    $(COMMON_PATH)/configs/audio/audio_platform_info_intcodec.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio/sku_$(sku)/audio_platform_info_intcodec.xml \
    hardware/qcom-caf/sdm660/audio/configs/sdm660/audio_output_policy.conf:$(TARGET_COPY_OUT_VENDOR)/etc/audio/sku_$(sku)/audio_output_policy.conf)

PRODUCT_COPY_FILES += $(foreach sku,$(filter 16051 17011,$(OPPO_SKUS)), \
    $(VENDOR_PATH)/proprietary/vendor/etc/mixer_paths_17011.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio/sku_$(sku)/mixer_paths_mtp.xml)

# Sound Trigger runs in the audio service.
PRODUCT_PACKAGES += \
    android.hardware.soundtrigger@2.3-impl \
    sound_trigger.primary.sdm660

PRODUCT_COPY_FILES += $(foreach sku,$(OPPO_SKUS), \
    $(COMMON_PATH)/configs/audio/sound_trigger_mixer_paths.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio/sku_$(sku)/sound_trigger_mixer_paths.xml \
    $(COMMON_PATH)/configs/audio/sound_trigger_platform_info.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio/sku_$(sku)/sound_trigger_platform_info.xml)

# Bluetooth
PRODUCT_PACKAGES += \
    android.hardware.bluetooth@1.0-service \
    android.hardware.bluetooth.audio-impl \
    audio.bluetooth.default

PRODUCT_COPY_FILES += \
    frameworks/av/services/audiopolicy/config/bluetooth_audio_policy_configuration_7_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration_7_0.xml \
    $(COMMON_PATH)/init/init.bluetooth.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.bluetooth.rc \
    frameworks/native/data/etc/android.hardware.bluetooth.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth.xml \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml

# Camera
PRODUCT_PACKAGES += \
    android.hardware.camera.provider-service_32.lineage \
    camera.sdm660 \
    libmmcamera2_iface_modules \
    libmmcamera2_mct_shimlayer \
    libmmcamera2_pp_buf_mgr

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/init.camera.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.camera.rc \
    $(COMMON_PATH)/configs/media/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml \
    frameworks/native/data/etc/android.hardware.camera.flash-autofocus.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.flash-autofocus.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml

# Cellular
PRODUCT_PACKAGES += \
    IPACM_cfg.xml \
    ipacm \
    QtiTelephonyCompat \
    rfsa_daemon \
    vndservicemanager

# The integrated modem and DSPs use the MSM layout.
PRODUCT_PACKAGES += $(foreach proc,adsp cdsp mpss slpi, \
    $(foreach link,hlos ramdumps readonly_firmware readonly_vendor_firmware readwrite shared, \
        rfs_msm_$(proc)_$(link)_symlink))

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/init.radio.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.radio.rc \
    $(COMMON_PATH)/init/init.radio.sh:$(TARGET_COPY_OUT_VENDOR)/bin/init.radio.sh

PRODUCT_COPY_FILES += $(foreach feature,cdma gsm, \
    frameworks/native/data/etc/android.hardware.telephony.$(feature).xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.$(feature).xml)

# IMS
PRODUCT_PACKAGES += \
    ims-ext-common \
    ims_ext_common.xml \
    qti-telephony-hidl-wrapper \
    qti-telephony-utils \
    qti_telephony_hidl_wrapper.xml \
    qti_telephony_utils.xml

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.telephony.ims.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.ims.xml \
    $(COMMON_PATH)/configs/permissions/privapp-permissions-ims.xml:$(TARGET_COPY_OUT_SYSTEM_EXT)/etc/permissions/privapp-permissions-ims.xml

# MDSS display HALs and Adreno 512
PRODUCT_PACKAGES += \
    android.hardware.light-service.lineage \
    android.hardware.graphics.composer@2.1-service \
    android.hardware.graphics.mapper@3.0-impl-qti-display \
    android.hardware.graphics.mapper@4.0-impl-qti-display \
    gralloc.sdm660 \
    hwcomposer.qcom \
    vendor.qti.hardware.display.allocator-service \
    vendor.qti.hardware.memtrack-service

PRODUCT_COPY_FILES += $(foreach feature,opengles.aep vulkan.compute-0 vulkan.level-0 vulkan.version-1_1,\
    frameworks/native/data/etc/android.hardware.$(feature).xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.$(feature).xml)

# DRM
PRODUCT_PACKAGES += android.hardware.drm-service.clearkey

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/init.drm.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.drm.rc

# DSP
PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/init.dsp.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.dsp.rc

# Fingerprint
PRODUCT_PACKAGES += \
    android.hardware.biometrics.fingerprint@2.1-service.oppo

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.fingerprint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.fingerprint.xml

# GNSS
PRODUCT_SOONG_NAMESPACES += hardware/qcom/sm7250/gps

PRODUCT_PACKAGES += \
    android.hardware.gnss@2.1-impl-qti \
    android.hardware.gnss@2.1-service-qti \
    flp.conf \
    libbatching \
    libgeofencing \
    libgnss

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/configs/gps.conf:$(TARGET_COPY_OUT_VENDOR)/etc/gps.conf \
    $(COMMON_PATH)/init/init.gnss.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.gnss.rc \
    frameworks/native/data/etc/android.hardware.location.gps.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.location.gps.xml

# Health
PRODUCT_PACKAGES += android.hardware.health-service.example
PRODUCT_PACKAGES += android.hardware.health-service.example_recovery

# Keymaster and Gatekeeper
PRODUCT_PACKAGES += \
    android.hardware.gatekeeper@1.0-impl \
    android.hardware.gatekeeper@1.0-service \
    android.hardware.keymaster@3.0-impl \
    android.hardware.keymaster@3.0-service

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/init.tee.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.tee.rc

# Power and off-screen gestures
PRODUCT_SOONG_NAMESPACES += \
    hardware/google/interfaces \
    hardware/google/pixel/power-libperfmgr \
    hardware/lineage/interfaces/power-libperfmgr

PRODUCT_PACKAGES += \
    android.hardware.power-service.lineage-libperfmgr \
    vendor.lineage.touch-service.sdm660

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/configs/cgroups.json:$(TARGET_COPY_OUT_VENDOR)/etc/cgroups.json \
    $(COMMON_PATH)/configs/keylayout/touchpanel.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/touchpanel.kl \
    $(COMMON_PATH)/configs/powerhint.json:$(TARGET_COPY_OUT_VENDOR)/etc/powerhint.json \
    $(COMMON_PATH)/configs/task_profiles.json:$(TARGET_COPY_OUT_VENDOR)/etc/task_profiles.json

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/init.power.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.power.rc

# Sensors
PRODUCT_PACKAGES += \
    android.hardware.sensors-service.multihal \
    android.hardware.sensors@2.0-subhal-impl-1.0:64

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/configs/sensors/hals.conf:$(TARGET_COPY_OUT_VENDOR)/etc/sensors/hals.conf \
    $(COMMON_PATH)/init/init.sensors.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.sensors.rc

PRODUCT_COPY_FILES += $(foreach sensor,accelerometer compass gyroscope light proximity stepcounter stepdetector, \
    frameworks/native/data/etc/android.hardware.sensor.$(sensor).xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.$(sensor).xml)

# Thermal
PRODUCT_PACKAGES += android.hardware.thermal-service.qti

# Micro-USB port status
PRODUCT_PACKAGES += android.hardware.usb-service.sdm660

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/init/init.qcom.usb.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.qcom.usb.rc \
    frameworks/native/data/etc/android.hardware.usb.host.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.host.xml \
    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml

# Vibrator
PRODUCT_PACKAGES += android.hardware.vibrator-service.legacy

# Video codecs
PRODUCT_PACKAGES += \
    android.hardware.media.omx@1.0-service \
    libOmxCore:32 \
    libOmxVdec:32 \
    libOmxVenc:32 \
    libstagefrighthw:32

PRODUCT_COPY_FILES += $(foreach codec,audio telephony video, \
    frameworks/av/media/libstagefright/data/media_codecs_google_$(codec).xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_$(codec).xml)

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/configs/media/media_codecs.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs.xml \
    $(COMMON_PATH)/configs/media/media_codecs_performance.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_performance.xml \
    $(COMMON_PATH)/configs/media/mediacodec.policy:$(TARGET_COPY_OUT_VENDOR)/etc/seccomp_policy/mediacodec.policy

# Wi-Fi
PRODUCT_PACKAGES += \
    android.hardware.wifi-service \
    hostapd \
    wlan_bdf_symlink \
    wlan_mac_symlink \
    wpa_supplicant \
    wpa_supplicant.conf

PRODUCT_COPY_FILES += \
    $(COMMON_PATH)/configs/wifi/WCNSS_qcom_cfg.ini:$(TARGET_COPY_OUT_VENDOR)/firmware/wlan/qca_cld/WCNSS_qcom_cfg.ini \
    $(COMMON_PATH)/configs/wifi/p2p_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/p2p_supplicant_overlay.conf \
    $(COMMON_PATH)/configs/wifi/wpa_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant_overlay.conf \
    $(COMMON_PATH)/init/init.qcom.wifi.sh:$(TARGET_COPY_OUT_VENDOR)/bin/init.qcom.wifi.sh \
    $(COMMON_PATH)/init/init.wifi.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.wifi.rc \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml \
    frameworks/native/data/etc/android.hardware.wifi.direct.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.direct.xml \
    frameworks/native/data/etc/android.hardware.wifi.passpoint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.passpoint.xml

# Proprietary files
$(call inherit-product-if-exists, $(VENDOR_PATH)/sdm660-common-vendor.mk)
