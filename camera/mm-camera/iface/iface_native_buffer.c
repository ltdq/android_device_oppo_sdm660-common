// SPDX-License-Identifier: Apache-2.0

#include "iface_native_buffer.h"

#include <errno.h>
#include <linux/dma-buf.h>
#include <linux/ion.h>
#include <linux/msm_ion.h>

int iface_init_native_buffer(struct camera_frame_buffer *frame, int index, int ion_fd,
                             const cam_frame_len_offset_t *layout, int cached, uint8_t adsp,
                             enum smmu_attach_mode mode)
{
    if (mode == SECURE_MODE)
        return allocate_frame(frame, index, ion_fd, layout, 0, ION_SECURE_DISPLAY_HEAP_ID,
                              ION_FLAG_SECURE | ION_FLAG_CP_CAMERA);
    if (mode != NON_SECURE_MODE) {
        errno = EINVAL;
        return -1;
    }
    return allocate_frame(frame, index, ion_fd, layout, cached,
                          adsp ? ION_ADSP_HEAP_ID : ION_SYSTEM_HEAP_ID, ION_FLAG_CACHED);
}

void iface_deinit_native_buffer(struct camera_frame_buffer *frame, int ion_fd)
{
    (void)ion_fd;
    release_frame(frame);
}

int iface_do_cache_inv_ion(int ion_fd, const struct camera_frame_buffer *frame, uint32_t access)
{
    (void)ion_fd;
    if (!frame || !frame->mapping) {
        errno = EINVAL;
        return -1;
    }
    _Static_assert(CPU_HAS_READ == DMA_BUF_SYNC_READ && CPU_HAS_WRITTEN == DMA_BUF_SYNC_WRITE,
                   "IFACE access flags");
    if (!access || (access & ~CPU_HAS_READ_WRITTEN))
        return 0;
    return sync_frame(frame->fd, access);
}
