// SPDX-License-Identifier: Apache-2.0

#include "camera_buffers.h"

#include <errno.h>
#include <limits.h>
#include <linux/dma-buf.h>
#include <linux/ion.h>
#include <linux/msm_ion.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

_Static_assert(sizeof(struct camera_frame_buffer) == 0x334, "IFACE queue stride");
_Static_assert(offsetof(struct camera_frame_buffer, buffer.m.planes) == 0x3c, "IFACE V4L2");
_Static_assert(offsetof(struct camera_frame_buffer, addresses) == 0x22c, "IFACE addresses");
_Static_assert(offsetof(struct camera_frame_buffer, allocations) == 0x24c, "IFACE allocation");
_Static_assert(offsetof(struct camera_frame_buffer, descriptors) == 0x2ec, "IFACE descriptors");
_Static_assert(offsetof(struct camera_frame_buffer, cached) == 0x32c, "IFACE cache state");
_Static_assert(offsetof(cam_frame_len_offset_t, frame_len) == 0x184, "IFACE plane layout");
_Static_assert(ION_IOC_ALLOC == 0xc0184900, "Expected the fd-based ION UAPI");

int allocate_frame(struct camera_frame_buffer *frame, uint32_t index, int ion_fd,
                   const cam_frame_len_offset_t *layout, int cached,
                   uint32_t heap, uint32_t flags)
{
    if (!frame || !layout || !layout->num_planes || layout->num_planes > VIDEO_MAX_PLANES ||
        !layout->frame_len || layout->frame_len > INT_MAX - 4095) {
        errno = EINVAL;
        return -1;
    }
    uint32_t remaining = layout->frame_len;
    for (unsigned i = 0; i < layout->num_planes; ++i) {
        if (layout->mp[i].len > remaining) {
            errno = EINVAL;
            return -1;
        }
        remaining -= layout->mp[i].len;
    }

    const int secure = (flags & ION_FLAG_SECURE) != 0;
    struct ion_allocation_data request = {
        .len = (layout->frame_len + 4095u) & ~4095u,
        .heap_id_mask = ION_HEAP(heap),
        .flags = flags,
    };
    int rc;
    do {
        rc = ioctl(ion_fd, ION_IOC_ALLOC, &request);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0)
        return rc;

    void *mapping = NULL;
    if (!secure) {
        mapping = mmap(NULL, request.len, PROT_READ | PROT_WRITE, MAP_SHARED, request.fd, 0);
        if (mapping == MAP_FAILED) {
            int error = errno;
            close(request.fd);
            errno = error;
            return -1;
        }
    }

    memset(frame, 0, sizeof(*frame));
    frame->mapping = mapping;
    frame->fd = request.fd;
    frame->cached = secure ? 0 : cached;
    frame->buffer.index = index;
    frame->buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    frame->buffer.memory = V4L2_MEMORY_USERPTR;
    frame->buffer.m.planes = frame->planes;
    frame->buffer.length = layout->num_planes;
    frame->allocations[0].length = request.len;
    frame->allocations[0].alignment = secure ? 0x200000 : 4096;
    frame->allocations[0].heap_mask = request.heap_id_mask;
    frame->allocations[0].flags = request.flags;
    frame->allocations[0].handle = request.fd;
    frame->descriptors[0].handle = request.fd;
    frame->descriptors[0].fd = request.fd;
    uintptr_t address = (uintptr_t)mapping;
    for (unsigned i = 0; i < layout->num_planes; ++i) {
        frame->planes[i].m.userptr = request.fd;
        frame->planes[i].length = layout->mp[i].len;
        frame->planes[i].data_offset = layout->mp[i].offset;
        if (!secure)
            frame->addresses[i] = address;
        address += layout->mp[i].len;
    }
    return 0;
}

int release_frame(struct camera_frame_buffer *frame)
{
    if (!frame || !frame->allocations[0].length)
        return -EINVAL;
    if (frame->mapping)
        munmap(frame->mapping, frame->allocations[0].length);
    close(frame->descriptors[0].fd);
    memset(frame, 0, sizeof(*frame));
    return 0;
}

static int sync_buffer(int fd, uint64_t flags)
{
    struct dma_buf_sync sync = {.flags = flags};
    int rc;
    do {
        rc = ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    } while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    return rc;
}

int sync_frame(int fd, uint32_t access)
{
    if (sync_buffer(fd, DMA_BUF_SYNC_START | access) < 0)
        return -1;
    return sync_buffer(fd, DMA_BUF_SYNC_END | access);
}
