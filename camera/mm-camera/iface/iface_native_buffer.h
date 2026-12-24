// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "camera_buffers.h"

int iface_init_native_buffer(struct camera_frame_buffer *frame, int index, int ion_fd,
                             const cam_frame_len_offset_t *layout, int cached,
                             uint8_t adsp, enum smmu_attach_mode mode);
void iface_deinit_native_buffer(struct camera_frame_buffer *frame, int ion_fd);
int iface_do_cache_inv_ion(int ion_fd, const struct camera_frame_buffer *frame, uint32_t access);
