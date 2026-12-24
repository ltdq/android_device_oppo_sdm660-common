// SPDX-License-Identifier: Apache-2.0
#include <stddef.h>
#include <linux/media.h>
#include "iface.h"
#include "mct_util.h"

#define OFFSET(type, field, offset) \
    _Static_assert(offsetof(type, field) == (offset), #type "." #field)

_Static_assert(sizeof(void *) == 4, "C.19 is ARM32");
_Static_assert(sizeof(iface_frame_buffer_t) == 0x334, "IFACE queue stride");
_Static_assert(sizeof(mct_bus_msg_isp_sof_t) == 100, "C.19 SOF");
_Static_assert(sizeof(mct_stream_info_t) == 0xc700, "C.19 MCT stream");
_Static_assert(sizeof(sensor_src_port_cap_t) == 0x250, "C.19 sensor capabilities");
_Static_assert(sizeof(sensor_out_info_t) == 0x210, "C.19 sensor configuration");
OFFSET(sensor_out_info_t, max_fps, 0x48);
OFFSET(sensor_out_info_t, meta_cfg, 0x70);
OFFSET(sensor_out_info_t, is_dummy, 0x164);
OFFSET(isp_buf_divert_t, identity, 0x80);
OFFSET(isp_buf_divert_t, buffer_access, 0xc8);
OFFSET(isp_buf_divert_ack_t, buffer_access, 0x28);
OFFSET(mct_bus_msg_isp_sof_t, reserved, 0x60);
OFFSET(mct_event_t, u.ctrl_event.current_frame_id, 0x14);
OFFSET(mct_event_t, u.module_event.module_event_data, 0x18);
OFFSET(mct_module_t, module_private, 0x38);
OFFSET(mct_module_t, process_event, 0x40);
OFFSET(mct_module_t, set_session_data, 0x58);
OFFSET(mct_port_t, port_private, 0xdc);
OFFSET(mct_port_t, event_func, 0xe0);
OFFSET(mct_stream_t, streaminfo, 0x28);
OFFSET(mct_stream_map_buf_t, buf_planes, 0x18);
OFFSET(mct_stream_info_t, img_buffer_list, 0x1b0);
OFFSET(mct_stream_info_t, pp_config.rotation, 0xc190);
OFFSET(mct_stream_info_t, reprocess_config, 0xc348);
OFFSET(mct_stream_info_t, reprocess_config.pp_feature_config, 0xc4e8);
OFFSET(mct_stream_info_t, num_bufs, 0xc6c0);
OFFSET(mct_stream_info_t, is_secure, 0xc6e4);
_Static_assert(MCT_EVENT_MODULE_IFACE_REQUEST_META_STREAM_INFO == 151 &&
               MCT_EVENT_MODULE_ISP_HDR == 164 &&
               MCT_EVENT_MODULE_FE_SOF == 172 &&
               MCT_EVENT_CONTROL_HW_WAKEUP == 27,
               "OPPO MCT event numbering");
_Static_assert(MCT_BUS_MSG_FRAME_DROP == 83 &&
               MCT_BUS_MSG_FRAME_SKIP == 97 &&
               MCT_BUS_MSG_IFACE_METADATA == 105 &&
               MCT_BUS_MSG_BUF_DIVERT_INFO == 116 &&
               MCT_BUS_MSG_ISP_RD_DONE == 122, "OPPO bus messages");

/* The R11 media controller retains the v4.4 entity group IDs. */
__attribute__((visibility("hidden")))
int mct_util_match_subdev_type(struct media_entity_desc entity, uint32_t group, uint32_t type)
{
    return entity.type == type && entity.group_id == group;
}
