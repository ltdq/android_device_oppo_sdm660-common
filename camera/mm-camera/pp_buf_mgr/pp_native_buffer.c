// SPDX-License-Identifier: Apache-2.0

#include "pp_native_buffer.h"

#include <errno.h>
#include <linux/dma-buf.h>
#include <linux/ion.h>
#include <linux/msm_ion.h>

int pp_init_native_buffer(struct camera_frame_buffer *frame, int ion_fd, uint32_t index,
                          const cam_frame_len_offset_t *layout, uint32_t cached)
{
    return allocate_frame(frame, index, ion_fd, layout, cached, ION_SYSTEM_HEAP_ID,
                          cached ? ION_FLAG_CACHED : 0);
}

int pp_deinit_native_buf(struct camera_frame_buffer *frame, int ion_fd)
{
    (void)ion_fd;
    return release_frame(frame);
}

int pp_buf_mgr_get_buf_handle(void *manager, struct camera_fd *data)
{
    (void)manager;
    if (!data || data->fd < 0)
        return -EINVAL;
    data->handle = data->fd;
    return 0;
}

int pp_buf_mgr_cacheops(void *manager, void *address, int fd, int length, uint32_t op)
{
    (void)manager;
    if (fd < 0 || length < 0 || (op && !address)) {
        errno = EINVAL;
        return -1;
    }
    // PP uses 0/1/2/3 for no-op/invalidate/clean/clean+invalidate.
    // The 4.19 dma-buf ioctl synchronizes the entire allocation.
    if (!op)
        return 0;
    return sync_frame(fd, op == 1   ? DMA_BUF_SYNC_READ
                          : op == 2 ? DMA_BUF_SYNC_WRITE
                                    : DMA_BUF_SYNC_RW);
}

int pp_native_buf_mgr_cacheops(void *manager, void *address, int fd, int length, uint32_t op)
{
    // Native buffers historically fall back to a bidirectional flush.
    return pp_buf_mgr_cacheops(manager, address, fd, length, op ? op : 3);
}
