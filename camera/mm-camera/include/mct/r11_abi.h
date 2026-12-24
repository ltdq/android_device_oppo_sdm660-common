// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "cam_intf.h"
#include "mm_camera_oppo_stream.h"

/*
 * The daemon inserts the stream parameters before PP in mct_stream_info_t.
 * Each feature descriptor is 472 bytes, including OPPO's HDR settings.
 * IFACE reads only the mask and rotation. All other bytes travel unchanged
 * between the ISP, IFACE and the post-processing modules.
 */
struct r11_pp_config {
    cam_feature_mask_t feature_mask;
    uint8_t reserved[24];
    cam_rotation_t rotation;
    uint8_t settings[436];
};

struct r11_reprocess_config {
    cam_reprocess_type_enum_t pp_type;
    union {
        cam_pp_online_src_config_t online;
        cam_pp_offline_src_config_t offline;
    };
    struct r11_pp_config pp_feature_config;
};

/* Data read by set_session_data and query_mod in the C.19 ARM modules. */
struct r11_session_data {
    uint8_t stream_config[0x210];
    uint32_t apply_delay;
    uint32_t reporting_delay;
    uint8_t pipeline[0x3d8 - 0x218];
    uint32_t zzhdr_available;
};

struct r11_pipeline_cap {
    uint8_t modules[0x1494];
    uint32_t plane_padding;
};

/*
 * The MCT receives the stock IDs emitted by mm_camera_oppo_metadata_map.inc
 * and mm_camera_oppo_stream.c. Keep native HAL enums local to that HAL.
 */
#define CAM_INTF_PARM_HAL_VERSION 1
#define CAM_INTF_PARM_DIS_ENABLE 14
#define CAM_INTF_PARM_HFR 37
#define CAM_INTF_PARM_BESTSHOT_MODE 47
#define CAM_INTF_PARM_FRAMESKIP 48
#define CAM_INTF_PARM_SENSOR_HDR 56
#define CAM_INTF_PARM_VT 59
#define CAM_INTF_PARM_CDS_MODE 93
#define CAM_INTF_PARM_ADV_CAPTURE_MODE 97
#define CAM_INTF_META_STREAM_INFO 114
#define CAM_INTF_META_CAPTURE_INTENT 125
#define CAM_INTF_META_STREAM_ID 164
#define CAM_INTF_PARM_UPDATE_DEBUG_LEVEL 181
#define CAM_INTF_META_USE_AV_TIMER 202
#define CAM_INTF_META_BINNING_CORRECTION_MODE 270
#define CAM_STREAM_PARAM_TYPE_DO_REPROCESS 98
#define CAM_STREAM_PARAM_TYPE_SET_BUNDLE_INFO 99

/*
 * See mm_camera_oppo_format.c. The four extra plain RAW formats and depth
 * modes have no C.19 ID. Keep their switch cases outside the wire range.
 */
#define R11_FORMAT(fmt) ((cam_format_t)( \
    (fmt) == CAM_FORMAT_MAX ? 124 : \
    (fmt) < CAM_FORMAT_BAYER_RAW_PLAIN16_10BPP_GBRG ? (fmt) : \
    (fmt) >= CAM_FORMAT_JPEG_RAW_8BIT && (fmt) < CAM_FORMAT_DEPTH16 ? \
    (fmt) - 4 : 0x100 + (fmt)))
