# SPDX-License-Identifier: Apache-2.0

COMMON_PATH := device/oppo/sdm660-common

TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-a
TARGET_CPU_ABI := arm64-v8a
TARGET_CPU_VARIANT := generic
TARGET_CPU_VARIANT_RUNTIME := kryo
TARGET_2ND_ARCH := arm
TARGET_2ND_ARCH_VARIANT := armv7-a-neon
TARGET_2ND_CPU_ABI := armeabi-v7a
TARGET_2ND_CPU_ABI2 := armeabi
TARGET_2ND_CPU_VARIANT := generic
TARGET_2ND_CPU_VARIANT_RUNTIME := cortex-a73

TARGET_BOARD_PLATFORM := sdm660
TARGET_BOOTLOADER_BOARD_NAME := sdm660
TARGET_NO_BOOTLOADER := true
TARGET_SCREEN_DENSITY := 480
TARGET_SCREEN_WIDTH := 1080

# ColorOS packs the project DTBs after Image.gz in a v1 boot image.
TARGET_KERNEL_SOURCE := kernel/oppo/sdm660
TARGET_KERNEL_ARCH := arm64
TARGET_KERNEL_VERSION := 4.19
TARGET_KERNEL_CLANG_COMPILE := true
TARGET_KERNEL_CONFIG := vendor/sdm660-perf_defconfig vendor/oppo/sdm660-common.config
BOARD_KERNEL_IMAGE_NAME := Image.gz-dtb
BOARD_BOOTIMG_HEADER_VERSION := 1
BOARD_KERNEL_BASE := 0x00000000
BOARD_KERNEL_PAGESIZE := 4096
BOARD_MKBOOTIMG_ARGS += --header_version $(BOARD_BOOTIMG_HEADER_VERSION)
BOARD_KERNEL_CMDLINE := console=ttyMSM0,115200n8 androidboot.console=ttyMSM0 \
    earlycon=msm_serial_dm,0xc170000 androidboot.hardware=qcom \
    service_locator.enable=1 firmware_class.path=/vendor/firmware_mnt/image

BOARD_VENDOR_SEPOLICY_DIRS += $(COMMON_PATH)/sepolicy/vendor

# Select the SDM660 4.19 HAL family in BoardConfigQcom.mk.
BOARD_USES_QCOM_HARDWARE := true
TARGET_ENFORCES_QSSI := true

# The ramdisk mounts separate system and vendor partitions.
TARGET_COPY_OUT_VENDOR := vendor
AB_OTA_UPDATER := false

# Static partition ceilings shared by R11 and R11s.
BOARD_BOOTIMAGE_PARTITION_SIZE := 67108864
BOARD_RECOVERYIMAGE_PARTITION_SIZE := 67108864
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 3481272320
BOARD_VENDORIMAGE_PARTITION_SIZE := 1073741824
BOARD_CACHEIMAGE_PARTITION_SIZE := 268435456
BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE := ext4
TARGET_USERIMAGES_USE_EXT4 := true
TARGET_USERIMAGES_USE_F2FS := true
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_USERDATAIMAGE_FILE_SYSTEM_TYPE := f2fs
BOARD_USES_METADATA_PARTITION := true
TARGET_USES_LOGDUMP_AS_METADATA := true
TARGET_RECOVERY_FSTAB := $(COMMON_PATH)/init/fstab.qcom

# Audio
BOARD_SUPPORTS_OPENSOURCE_STHAL := true
BOARD_SUPPORTS_SOUND_TRIGGER := true

# Properties
TARGET_PRODUCT_PROP += $(COMMON_PATH)/product.prop
TARGET_SYSTEM_PROP += $(COMMON_PATH)/system.prop
TARGET_VENDOR_PROP += $(COMMON_PATH)/vendor.prop

# SELinux
include device/qcom/sepolicy_vndr/legacy-um/SEPolicy.mk
include device/lineage/sepolicy/qcom/sepolicy.mk
include device/lineage/sepolicy/libion/sepolicy.mk
include device/lineage/sepolicy/libperfmgr/sepolicy.mk

# VINTF
DEVICE_MANIFEST_FILE += $(COMMON_PATH)/configs/vintf/manifest.xml
DEVICE_MANIFEST_FILE += $(COMMON_PATH)/configs/vintf/manifest_audio.xml
DEVICE_MANIFEST_FILE += $(COMMON_PATH)/configs/vintf/manifest_bluetooth.xml
DEVICE_MANIFEST_FILE += $(COMMON_PATH)/configs/vintf/manifest_radio.xml
DEVICE_MANIFEST_FILE += $(COMMON_PATH)/configs/vintf/manifest_soundtrigger.xml
DEVICE_MANIFEST_FILE += $(COMMON_PATH)/configs/vintf/manifest_tee.xml

DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += \
    hardware/qcom-caf/common/vendor_framework_compatibility_matrix.xml
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += $(COMMON_PATH)/configs/vintf/fingerprint_matrix.xml

# Wi-Fi
BOARD_WLAN_DEVICE := qcwcn
BOARD_HOSTAPD_DRIVER := NL80211
BOARD_HOSTAPD_PRIVATE_LIB := lib_driver_cmd_$(BOARD_WLAN_DEVICE)
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := lib_driver_cmd_$(BOARD_WLAN_DEVICE)
WIFI_DRIVER_STATE_CTRL_PARAM := "/dev/wlan"
WIFI_DRIVER_STATE_ON := "ON"
WIFI_DRIVER_STATE_OFF := "OFF"
WIFI_HIDL_FEATURE_DUAL_INTERFACE := true
WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true
