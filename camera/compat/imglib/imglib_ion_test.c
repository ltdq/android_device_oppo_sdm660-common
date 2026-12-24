// SPDX-License-Identifier: Apache-2.0

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/ion.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "imglib_ion.h"

static int buffer_fd;
static int calls;
static int errors[3];
static uint64_t sync_flags[3];

int __wrap_ioctl(int fd, unsigned int request, ...)
{
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);

    assert(calls < 3);
    int index = calls++;
    if (request == ION_IOC_ALLOC) {
        struct ion_allocation_data *data = arg;
        assert(fd == 42 && data->len == 4096 && data->heap_id_mask == (1U << 25));
        assert(data->flags == ION_FLAG_CACHED && data->unused == 0);
        data->fd = buffer_fd;
    } else if (request == DMA_BUF_IOCTL_SYNC) {
        assert(fd == buffer_fd);
        sync_flags[index] = ((struct dma_buf_sync *)arg)->flags;
    } else {
        assert(fd == 42 && request == ION_IOC_HEAP_QUERY && arg == &buffer_fd);
        return 7;
    }
    if (errors[index]) {
        errno = errors[index];
        errors[index] = 0;
        return -1;
    }
    return 0;
}

static void check_handles(void)
{
    struct img_allocation alloc = {4096, 4096, 1U << 25, ION_FLAG_CACHED, -1};
    errors[0] = ENOMEM;
    assert(imion(42, 0xc0144900, &alloc) == -1 && errno == ENOMEM && alloc.handle == -1);
    errors[1] = EINTR;
    assert(imion(42, 0xc0144900, &alloc) == 0 && alloc.handle == buffer_fd && calls == 3);

    calls = 0;
    struct img_fd data = {alloc.handle, -1};
    assert(imion(42, 0xc0084904, &data) == 0 && data.fd == buffer_fd);
    data.fd = -1;
    assert(imion(42, 0xc0084902, &data) == 0 && data.fd == buffer_fd);
    data.handle = -1;
    assert(imion(42, 0xc0084905, &data) == 0 && data.handle == buffer_fd);
    assert(imion(42, 0xc0044901, &data.handle) == 0 && fcntl(buffer_fd, F_GETFD) >= 0);
    data.handle = 0;
    assert(imion(42, 0xc0044901, &data.handle) == -1 && errno == ENOTTY);
    assert(imion(42, 0xc0144900, NULL) == -1 && errno == EFAULT);
    assert(calls == 0);
    assert(imion(42, ION_IOC_HEAP_QUERY, &buffer_fd) == 7 && calls == 1);
}

static void check_cache(void)
{
    struct img_flush flush = {.handle = buffer_fd, .offset = 64, .length = 4032};
    struct img_custom custom = {.flush = &flush};
    const int directions[] = {DMA_BUF_SYNC_WRITE, DMA_BUF_SYNC_READ, DMA_BUF_SYNC_RW};
    for (int i = 0; i < 3; i++) {
        calls = 0;
        custom.cmd = 0xc0144d00 + i;
        assert(imion(42, 0xc0084906, &custom) == 0 && calls == 2);
        assert(sync_flags[0] == (uint64_t)(DMA_BUF_SYNC_START | directions[i]));
        assert(sync_flags[1] == (uint64_t)(DMA_BUF_SYNC_END | directions[i]));
    }

    flush.fd = buffer_fd;
    flush.handle = -1;
    calls = 0;
    errors[0] = EIO;
    assert(imion(42, 0xc0084906, &custom) == -1 && errno == EIO && calls == 1);
    calls = 0;
    errors[1] = EAGAIN;
    errors[2] = EPERM;
    assert(imion(42, 0xc0084906, &custom) == -1 && errno == EPERM && calls == 3);
    assert(sync_flags[1] == sync_flags[2]);

    calls = 0;
    flush.offset = UINT32_MAX;
    assert(imion(42, 0xc0084906, &custom) == -1 && errno == EINVAL);
    custom.flush = NULL;
    assert(imion(42, 0xc0084906, &custom) == -1 && errno == EFAULT);
    custom.cmd = 0;
    assert(imion(42, 0xc0084906, &custom) == -1 && errno == ENOTTY && calls == 0);
}

int main(void)
{
    buffer_fd = memfd_create("imglib-test", MFD_CLOEXEC);
    assert(buffer_fd >= 0 && ftruncate(buffer_fd, 4096) == 0);
    check_handles();
    check_cache();
    assert(close(buffer_fd) == 0);
    return 0;
}
