// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "camera_buffers.h"

int pp_init_native_buffer(struct camera_frame_buffer *frame, int ion_fd, uint32_t index,
                          const cam_frame_len_offset_t *layout, uint32_t cached);
int pp_deinit_native_buf(struct camera_frame_buffer *frame, int ion_fd);
int pp_buf_mgr_get_buf_handle(void *manager, struct camera_fd *data);
int pp_buf_mgr_cacheops(void *manager, void *address, int fd, int length, uint32_t op);
int pp_native_buf_mgr_cacheops(void *manager, void *address, int fd, int length, uint32_t op);
