// SPDX-License-Identifier: Apache-2.0

#include "imglib_ion.h"

#include <errno.h>
#include <linux/dma-buf.h>
#include <linux/ion.h>
#include <stddef.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

_Static_assert(sizeof(struct img_allocation) == 20 && sizeof(struct img_fd) == 8 &&
               sizeof(struct img_custom) == 8 && sizeof(struct img_flush) == 20,
               "imglib expects the 32-bit ION ABI");
_Static_assert(ION_IOC_ALLOC == 0xc0184900 && offsetof(struct ion_allocation_data, fd) == 16,
               "The kernel must use fd-based ION");

static int fail(int error)
{
    errno = error;
    return -1;
}

static int allocate(int fd, struct img_allocation *old)
{
    // As in the 4.19 compatibility path, alignment is implicit in the heap.
    struct ion_allocation_data data = {
        .len = old->len,
        .heap_id_mask = old->heap_id_mask,
        .flags = old->flags,
    };
    int rc;
    do {
        rc = ioctl(fd, ION_IOC_ALLOC, &data);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0)
        old->handle = data.fd;
    return rc;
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

static int cache_op(const struct img_custom *custom)
{
    uint64_t direction;
    switch (custom->cmd) {
    case _IOWR('M', 0, struct img_flush):
        direction = DMA_BUF_SYNC_WRITE;
        break;
    case _IOWR('M', 1, struct img_flush):
        direction = DMA_BUF_SYNC_READ;
        break;
    case _IOWR('M', 2, struct img_flush):
        direction = DMA_BUF_SYNC_RW;
        break;
    default:
        return fail(ENOTTY);
    }

    const struct img_flush *flush = custom->flush;
    if (!flush)
        return fail(EFAULT);

    // img_cache_ops_external zeroes fd and fills only the imported handle.
    // img_buffer_cacheops supplies the dma-buf fd explicitly.
    int fd = flush->fd > 0 ? flush->fd : flush->handle;
    struct stat st;
    if (fstat(fd, &st) < 0)
        return -1;
    if ((uint64_t)flush->offset + flush->length > (uint64_t)st.st_size)
        return fail(EINVAL);

    // 4.19 exposes only whole-buffer sync through the dma-buf UAPI.
    if (sync_buffer(fd, DMA_BUF_SYNC_START | direction) < 0)
        return -1;
    return sync_buffer(fd, DMA_BUF_SYNC_END | direction);
}

// Only imglib's ioctl import is redirected here. Leave libc's ioctl and
// the rest of the camera provider's link namespace untouched.
int imion(int fd, unsigned int request, void *arg)
{
    if (fd < 0)
        return fail(EBADF);
    if (!arg && _IOC_TYPE(request) == 'I')
        return fail(EFAULT);

    // The fd is the handle. The caller owns and closes it exactly once.
    switch (request) {
    case _IOWR('I', 0, struct img_allocation):
        return allocate(fd, arg);
    case _IOWR('I', 1, int): // FREE, including libion's ABI probe
        return *(int *)arg == 0 ? fail(ENOTTY) : 0;
    case _IOWR('I', 2, struct img_fd): // MAP
    case _IOWR('I', 4, struct img_fd): { // SHARE
        struct img_fd *data = arg;
        data->fd = data->handle;
        return 0;
    }
    case _IOWR('I', 5, struct img_fd): { // IMPORT
        struct img_fd *data = arg;
        data->handle = data->fd;
        return 0;
    }
    case _IOWR('I', 6, struct img_custom):
        return cache_op(arg);
    default:
        return ioctl(fd, request, arg);
    }
}
