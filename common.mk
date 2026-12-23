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

# The product identity and CAF audio HAL both use ro.boot.product.vendor.sku.
OPPO_SKUS := $(basename $(notdir $(wildcard $(DEVICE_PATH)/configs/sku/*.prop)))
PRODUCT_COPY_FILES += $(foreach sku,$(OPPO_SKUS), \
    $(DEVICE_PATH)/configs/sku/$(sku).prop:$(TARGET_COPY_OUT_PRODUCT)/etc/sku/$(sku).prop)

# Proprietary files
$(call inherit-product-if-exists, $(VENDOR_PATH)/sdm660-common-vendor.mk)
