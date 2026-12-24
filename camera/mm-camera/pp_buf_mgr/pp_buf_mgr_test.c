// SPDX-License-Identifier: Apache-2.0

#undef NDEBUG
#include "pp_buf_mgr.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/ion.h>
#include <media/msmb_generic_buf_mgr.h>
#include <stdarg.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int ion_fd, media_fd, device_fd, last_allocated_fd;
static int fail_allocation, fail_append;
static unsigned int next_index, returned, completed;

static int zero_fd(void)
{
    int fd = openat(AT_FDCWD, "/dev/zero", O_RDWR | O_CLOEXEC);
    assert(fd >= 0);
    return fd;
}

// Bionic can lower a two-argument open to __open_2 with FORTIFY enabled.
int __wrap_open(const char *path, int flags, ...)
{
    assert(flags & O_CLOEXEC);
    int fd = zero_fd();
    if (!strcmp(path, "/dev/ion"))
        ion_fd = fd;
    else if (!strcmp(path, "/dev/media0"))
        media_fd = fd;
    else {
        assert(!strcmp(path, "/dev/v4l-subdev5"));
        device_fd = fd;
    }
    return fd;
}

int __wrap___open_2(const char *path, int flags)
{
    return __wrap_open(path, flags);
}

int __wrap_ioctl(int fd, unsigned int command, ...)
{
    va_list args;
    va_start(args, command);
    void *arg = va_arg(args, void *);
    va_end(args);

    if (command == ION_IOC_ALLOC) {
        assert(fd == ion_fd);
        if (fail_allocation && --fail_allocation == 0) {
            errno = ENOMEM;
            return -1;
        }
        last_allocated_fd = zero_fd();
        ((struct ion_allocation_data *)arg)->fd = last_allocated_fd;
    } else if (command == MEDIA_IOC_DEVICE_INFO) {
        assert(fd == media_fd);
        struct media_device_info *info = arg;
        memcpy(info->model, MSM_CONFIGURATION_NAME, sizeof(MSM_CONFIGURATION_NAME));
    } else if (command == MEDIA_IOC_ENUM_ENTITIES) {
        assert(fd == media_fd);
        struct media_entity_desc *entity = arg;
        assert(entity->id == (unsigned)MEDIA_ENT_ID_FLAG_NEXT);
        entity->id = 7;
        entity->group_id = MSM_CAMERA_SUBDEV_BUF_MNGR;
        entity->type = MEDIA_ENT_T_V4L2_SUBDEV;
        memcpy(entity->name, "v4l-subdev5", sizeof("v4l-subdev5"));
    } else {
        assert(fd == device_fd);
        struct msm_buf_mngr_info *buffer = arg;
        assert(buffer->session_id == 1 && buffer->stream_id == 2);
        assert(buffer->type == MSM_CAMERA_BUF_MNGR_BUF_PLANAR);
        if (command == VIDIOC_MSM_BUF_MNGR_GET_BUF) {
            buffer->index = next_index;
        } else if (command == VIDIOC_MSM_BUF_MNGR_PUT_BUF) {
            assert(buffer->index == next_index);
            ++returned;
        } else {
            assert(command == VIDIOC_MSM_BUF_MNGR_BUF_DONE && buffer->index == 3);
            assert(buffer->frame_id == 9 && buffer->timestamp.tv_usec == 77);
            ++completed;
        }
    }
    return 0;
}

struct mct_list *mct_list_find_custom(struct mct_list *head, void *key, mct_match match)
{
    return match(head->data, key) ? head : NULL;
}

struct mct_list *mct_list_append(struct mct_list *head, void *data, void *parent, mct_match match)
{
    static struct mct_list node;
    assert(!head && !parent && !match);
    if (fail_append)
        return NULL;
    node.data = data;
    return &node;
}

static void check_stream(void)
{
    void *handle = pp_buf_mgr_open();
    assert(handle && pp_buf_mgr_open() == handle);
    assert(pp_buf_mgr_close(handle));

    struct pp_mapping mapping = {.index = 3, .first_plane = &mapping};
    struct mct_list list = {.data = &mapping};
    struct pp_stream stream = {.identity = 0x10002, .buffers = &list};
    next_index = 4;
    assert(!pp_buf_mgr_get_buf(handle, &stream) && returned == 1);
    next_index = 3;
    assert(pp_buf_mgr_get_buf(handle, &stream) == &mapping);
    void *address = NULL;
    assert(pp_buf_mgr_get_vaddr(handle, 3, &stream, &address) && address == &mapping);
    struct timeval timestamp = {.tv_usec = 77};
    assert(pp_buf_mgr_put_buf(handle, stream.identity, 3, 8, timestamp) && returned == 2);
    assert(pp_buf_mgr_get_buf(handle, &stream) == &mapping);
    assert(pp_buf_mgr_buf_done(handle, stream.identity, 3, 9, timestamp) && completed == 1);
    assert(pp_buf_mgr_close(handle) && !pp_buf_mgr_close(handle));
    assert(fcntl(device_fd, F_GETFD) == -1 && errno == EBADF);
}

static void check_native(void)
{
    static struct pp_native manager;
    const cam_frame_len_offset_t layout = {
        .num_planes = 1, .mp = {{.len = 4096}}, .frame_len = 4096,
    };
    assert(pp_native_buf_mgr_init(&manager, 7));
    assert(pp_native_buf_mgr_init(&manager, 7));
    pp_native_buf_mgr_deinit(&manager);

    assert(!pp_native_buf_mgr_allocate_buff(&manager, 2, 1, 2, &layout, 1));
    struct pp_queue *queue = pp_native_buf_mgr_find_queue(&manager, 1, 2);
    assert(queue && queue->count == 2);
    fail_allocation = 2;
    assert(pp_native_buf_mgr_allocate_buff(&manager, 3, 1, 2, &layout, 1) < 0);
    assert(queue->count == 2 && fcntl(last_allocated_fd, F_GETFD) == -1 && errno == EBADF);
    assert(!pp_native_buf_mgr_allocate_buff(&manager, 8, 1, 2, &layout, 1));
    assert(pp_native_buf_mgr_allocate_buff(&manager, 1, 1, 2, &layout, 1) == -EINVAL);

    struct mct_list *list = NULL;
    fail_append = 1;
    assert(pp_native_manager_get_bufs(&manager, 1, 1, 2, &list) < 0 && !list);
    fail_append = 0;
    assert(pp_native_manager_get_bufs(&manager, 1, 1, 2, &list) == 1);
    struct camera_frame_buffer *frame = list->data;
    const uint32_t index = 0x07020000;
    assert(frame->busy && frame->buffer.index == index);
    assert(!pp_native_manager_put_buf(&manager, 1, 2, index) && !frame->busy);
    assert(!pp_native_buf_mgr_free_buff(&manager, 1, 2, index));
    assert(!pp_native_buf_manage_get_buf_info(&manager, 1, 2, index));
    assert(!pp_native_buf_mgr_allocate_buff(&manager, 1, 1, 2, &layout, 1));
    assert(pp_native_buf_manage_get_buf_info(&manager, 1, 2, index) == frame);

    for (unsigned session = 2; session <= PP_QUEUES; ++session)
        assert(!pp_native_buf_mgr_allocate_buff(&manager, 1, session, 2, &layout, 1));
    assert(!pp_native_buf_mgr_find_queue(&manager, 7, 2));
    pp_native_buf_mgr_free_queue(&manager, 1, 2);
    assert(pp_native_buf_mgr_find_queue(&manager, 7, 2) == queue);
    pp_native_buf_mgr_deinit(&manager);
    assert(fcntl(last_allocated_fd, F_GETFD) == -1 && errno == EBADF);
    assert(fcntl(ion_fd, F_GETFD) == -1 && errno == EBADF);
}

int main(void)
{
    check_stream();
    check_native();
    return 0;
}
