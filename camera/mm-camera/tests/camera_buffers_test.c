// SPDX-License-Identifier: Apache-2.0

#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/ion.h>
#include <linux/msm_ion.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "iface_native_buffer.h"
#include "pp_native_buffer.h"

static int dma_fd, inject_error;
static uint32_t heap_mask, expected_flags;
static unsigned sync_calls;
static uint64_t sync_flags[2];

int __wrap_ioctl(int fd, unsigned int request, ...)
{
    va_list args;
    va_start(args, request);
    void *data = va_arg(args, void *);
    va_end(args);
    if (inject_error) {
        errno = inject_error;
        inject_error = 0;
        return -1;
    }
    if (request == ION_IOC_ALLOC) {
        struct ion_allocation_data *alloc = data;
        assert(fd == 42 && alloc->len == 8192 && alloc->heap_id_mask == heap_mask);
        assert(alloc->flags == expected_flags && alloc->unused == 0);
        alloc->fd = dma_fd;
    } else {
        assert(request == DMA_BUF_IOCTL_SYNC && fd == dma_fd && sync_calls < 2);
        sync_flags[sync_calls++] = ((struct dma_buf_sync *)data)->flags;
    }
    return 0;
}

static const cam_frame_len_offset_t layout = {
    .num_planes = 2,
    .mp = {{.len = 4096}, {.len = 128, .offset = 64}},
    .frame_len = 4224,
};

static void check_heap(unsigned heap)
{
    const int secure = heap == ION_SECURE_DISPLAY_HEAP_ID;
    heap_mask = ION_HEAP(heap);
    expected_flags = secure ? ION_FLAG_SECURE | ION_FLAG_CP_CAMERA : ION_FLAG_CACHED;
    dma_fd = open("/dev/zero", O_RDWR | O_CLOEXEC);
    assert(dma_fd >= 0);
    struct camera_frame_buffer frame;
    inject_error = EINTR;
    assert(iface_init_native_buffer(&frame, 4, 42, &layout, 1, heap == ION_ADSP_HEAP_ID,
                                    secure ? SECURE_MODE : NON_SECURE_MODE) == 0);
    assert(frame.fd == dma_fd && frame.buffer.index == 4 && frame.buffer.length == 2);
    assert(frame.planes == frame.buffer.m.planes && frame.planes[1].length == 128);
    assert(frame.planes[0].m.userptr == (unsigned)dma_fd && frame.planes[1].data_offset == 64);
    assert(frame.cached == !secure && frame.allocations[0].length == 8192);
    if (secure) {
        assert(!frame.mapping && !frame.addresses[0] && !frame.addresses[1]);
        assert(iface_do_cache_inv_ion(42, &frame, CPU_HAS_READ) < 0);
    } else {
        assert(frame.mapping && frame.addresses[1] == (uintptr_t)frame.mapping + 4096);
        for (unsigned access = 1; access <= CPU_HAS_READ_WRITTEN; ++access) {
            sync_calls = 0;
            inject_error = EAGAIN;
            assert(iface_do_cache_inv_ion(42, &frame, access) == 0);
            assert(sync_calls == 2 && sync_flags[0] == (DMA_BUF_SYNC_START | access));
            assert(sync_flags[1] == (DMA_BUF_SYNC_END | access));
        }
        sync_calls = 0;
        inject_error = EIO;
        assert(iface_do_cache_inv_ion(42, &frame, CPU_HAS_WRITTEN) < 0 && !sync_calls);
    }
    iface_deinit_native_buffer(&frame, 42);
    assert(fcntl(dma_fd, F_GETFD) == -1 && errno == EBADF);
    iface_deinit_native_buffer(&frame, 42);
}

static void check_pp(unsigned cached)
{
    struct camera_frame_buffer frame;
    heap_mask = ION_HEAP(ION_SYSTEM_HEAP_ID);
    expected_flags = cached ? ION_FLAG_CACHED : 0;
    dma_fd = open("/dev/zero", O_RDWR | O_CLOEXEC);
    assert(dma_fd >= 0);
    assert(pp_init_native_buffer(&frame, 42, 7, &layout, cached) == 0);
    assert(frame.fd == dma_fd && frame.buffer.index == 7 && !frame.busy);
    struct camera_fd data = {.handle = -1, .fd = dma_fd};
    assert(pp_buf_mgr_get_buf_handle(NULL, &data) == 0 && data.handle == dma_fd);
    sync_calls = 0;
    assert(pp_buf_mgr_cacheops(NULL, NULL, dma_fd, 0, 0) == 0 && !sync_calls);
    for (unsigned op = 1; op <= 3; ++op) {
        sync_calls = 0;
        assert(pp_native_buf_mgr_cacheops(NULL, frame.mapping, dma_fd, 4096, op) == 0);
        assert(sync_calls == 2 && sync_flags[0] == (DMA_BUF_SYNC_START | op));
        assert(sync_flags[1] == (DMA_BUF_SYNC_END | op));
    }
    assert(pp_deinit_native_buf(&frame, 42) == 0);
    assert(fcntl(dma_fd, F_GETFD) == -1 && errno == EBADF);
    assert(pp_deinit_native_buf(&frame, 42) == -EINVAL);
}

int main(void)
{
    check_heap(ION_SYSTEM_HEAP_ID);
    check_heap(ION_ADSP_HEAP_ID);
    check_heap(ION_SECURE_DISPLAY_HEAP_ID);
    check_pp(0);
    check_pp(1);

    struct camera_frame_buffer frame = {0};
    cam_frame_len_offset_t invalid = layout;
    invalid.num_planes = VIDEO_MAX_PLANES + 1;
    assert(iface_init_native_buffer(&frame, 0, 42, &invalid, 1, 0, NON_SECURE_MODE) < 0);
    heap_mask = ION_HEAP(ION_SYSTEM_HEAP_ID);
    dma_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    assert(dma_fd >= 0);
    assert(iface_init_native_buffer(&frame, 0, 42, &layout, 1, 0, NON_SECURE_MODE) < 0);
    assert(fcntl(dma_fd, F_GETFD) == -1 && errno == EBADF);
    return 0;
}
