# SPDX-License-Identifier: Apache-2.0

COMMON_PATH := device/oppo/sdm660-common
VENDOR_PATH := vendor/oppo/sdm660-common

PRODUCT_SOONG_NAMESPACES += $(COMMON_PATH)
PRODUCT_SHIPPING_API_LEVEL := 25
PRODUCT_USE_DYNAMIC_PARTITIONS := false
DEVICE_PACKAGE_OVERLAYS += $(COMMON_PATH)/overlay

$(call inherit-product, frameworks/native/build/phone-xhdpi-4096-dalvik-heap.mk)
