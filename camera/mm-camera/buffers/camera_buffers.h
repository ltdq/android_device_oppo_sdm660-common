// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stddef.h>
#include <sys/time.h>
#include <cam_types.h>

struct camera_fd {
    int handle, fd;
};

/*
 * R11/R11s ARM layout shared by IFACE and the PP buffer manager. A single
 * contiguous dma-buf backs all planes. Keep the old per-plane storage so
 * the embedded queues retain their ARM32 offsets and stride.
 */
struct camera_frame_buffer {
    union {
        void *mapping;
        void *vaddr;
    };
    int fd;
    struct v4l2_buffer buffer;
    struct v4l2_plane planes[VIDEO_MAX_PLANES];
    union {
        uintptr_t addresses[VIDEO_MAX_PLANES];
        unsigned long addr[VIDEO_MAX_PLANES];
    };
    struct {
        uint32_t length, alignment, heap_mask, flags;
        int handle;
    } allocations[VIDEO_MAX_PLANES];
    struct camera_fd descriptors[VIDEO_MAX_PLANES];
    int cached;
    union {
        int registered; // IFACE
        int is_reg;
        int busy;       // PP
    };
};

#pragma GCC visibility push(hidden)
int allocate_frame(struct camera_frame_buffer *frame, uint32_t index, int ion_fd,
                   const cam_frame_len_offset_t *layout, int cached, uint32_t heap, uint32_t flags);
int release_frame(struct camera_frame_buffer *frame);
int sync_frame(int fd, uint32_t access);
#pragma GCC visibility pop
