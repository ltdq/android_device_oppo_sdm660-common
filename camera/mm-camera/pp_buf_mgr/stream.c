// SPDX-License-Identifier: Apache-2.0

#include "pp_buf_mgr.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/media.h>
#include <media/msmb_generic_buf_mgr.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

_Static_assert(offsetof(struct pp_stream, buffers) == 0x1b0, "MCT image list");
_Static_assert(offsetof(struct pp_mapping, first_plane) == 0x18, "MCT plane address");
_Static_assert(VIDIOC_MSM_BUF_MNGR_GET_BUF == 0xc06456e1, "32-bit camera buffer ABI");

// The stream API borrows mapped frames from the kernel and MCT. Only the
// native queues allocate memory. DMA_BUF_IOCTL_SYNC needs no ION device fd.
static struct {
    int fd;
    pthread_mutex_t lock;
    uint32_t refs;
    int unused_ion_fd;
} device = {.fd = -1, .lock = PTHREAD_MUTEX_INITIALIZER, .unused_ion_fd = -1};

static int request(int fd, unsigned int command, void *arg)
{
    int result;
    do {
        result = ioctl(fd, command, arg);
    } while (result < 0 && errno == EINTR);
    return result;
}

static int find_subdevice(int media)
{
    struct media_device_info info = {0};
    if (request(media, MEDIA_IOC_DEVICE_INFO, &info) < 0 ||
        strncmp(info.model, MSM_CONFIGURATION_NAME, sizeof(info.model)) != 0)
        return -1;

    uint32_t id = 0;
    for (;;) {
        struct media_entity_desc entity = {.id = id | MEDIA_ENT_ID_FLAG_NEXT};
        if (request(media, MEDIA_IOC_ENUM_ENTITIES, &entity) < 0 || entity.id <= id)
            return -1;
        id = entity.id;
        if (entity.type != MEDIA_ENT_T_V4L2_SUBDEV || entity.group_id != MSM_CAMERA_SUBDEV_BUF_MNGR)
            continue;

        char path[sizeof("/dev/") + sizeof(entity.name)];
        snprintf(path, sizeof(path), "/dev/%.*s", (int)sizeof(entity.name), entity.name);
        return open(path, O_RDWR | O_CLOEXEC);
    }
}

static int open_device(void)
{
    // Media devnode minors are allocated from a 256-bit bitmap.
    for (unsigned i = 0; i < 256; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/media%u", i);
        int media = open(path, O_RDWR | O_CLOEXEC);
        if (media < 0)
            continue;
        int fd = find_subdevice(media);
        close(media);
        if (fd >= 0)
            return fd;
    }
    return -1;
}

void *pp_buf_mgr_open(void)
{
    pthread_mutex_lock(&device.lock);
    if (!device.refs)
        device.fd = open_device();
    void *handle = NULL;
    if (device.fd >= 0 && device.refs < UINT32_MAX) {
        ++device.refs;
        handle = &device;
    }
    pthread_mutex_unlock(&device.lock);
    return handle;
}

int pp_buf_mgr_close(void *handle)
{
    pthread_mutex_lock(&device.lock);
    int valid = handle == &device && device.refs;
    if (valid && --device.refs == 0) {
        close(device.fd);
        device.fd = -1;
    }
    pthread_mutex_unlock(&device.lock);
    return valid;
}

static int match_index(void *data, void *key)
{
    const struct pp_mapping *mapping = data;
    return mapping && mapping->index == *(const uint32_t *)key;
}

static struct pp_mapping *find_mapping(const struct pp_stream *stream, uint32_t index)
{
    struct mct_list *node = mct_list_find_custom(stream->buffers, &index, match_index);
    return node ? node->data : NULL;
}

static struct msm_buf_mngr_info make_request(uint32_t identity)
{
    return (struct msm_buf_mngr_info){
        .session_id = identity >> 16,
        .stream_id = identity & 0xffff,
        .type = MSM_CAMERA_BUF_MNGR_BUF_PLANAR,
    };
}

struct pp_mapping *pp_buf_mgr_get_buf(void *handle, const struct pp_stream *stream)
{
    if (handle != &device || !stream || !stream->buffers)
        return NULL;

    struct msm_buf_mngr_info buffer = make_request(stream->identity);
    struct pp_mapping *mapping = NULL;
    pthread_mutex_lock(&device.lock);
    if (device.refs && request(device.fd, VIDIOC_MSM_BUF_MNGR_GET_BUF, &buffer) >= 0) {
        mapping = find_mapping(stream, buffer.index);
        // The stream can be torn down between mapping and acquisition.
        // Return the buffer to the kernel if MCT no longer knows its index.
        if (!mapping)
            request(device.fd, VIDIOC_MSM_BUF_MNGR_PUT_BUF, &buffer);
    }
    pthread_mutex_unlock(&device.lock);
    return mapping;
}

struct pp_mapping *pp_buf_mgr_get_buf_info(void *handle, uint32_t index,
                                           const struct pp_stream *stream)
{
    if (handle != &device || !stream || !stream->buffers)
        return NULL;
    pthread_mutex_lock(&device.lock);
    struct pp_mapping *mapping = device.refs ? find_mapping(stream, index) : NULL;
    pthread_mutex_unlock(&device.lock);
    return mapping;
}

int pp_buf_mgr_get_vaddr(void *handle, uint32_t index, const struct pp_stream *stream,
                         void **address)
{
    struct pp_mapping *mapping = pp_buf_mgr_get_buf_info(handle, index, stream);
    if (!mapping || !address)
        return 0;
    *address = mapping->first_plane;
    return 1;
}

static int return_buffer(void *handle, uint32_t identity, uint32_t index, uint32_t frame,
                         struct timeval timestamp, unsigned int command)
{
    struct msm_buf_mngr_info buffer = make_request(identity);
    buffer.index = index;
    buffer.frame_id = frame;
    buffer.timestamp = timestamp;

    pthread_mutex_lock(&device.lock);
    int ok = handle == &device && device.refs && request(device.fd, command, &buffer) >= 0;
    pthread_mutex_unlock(&device.lock);
    return ok;
}

int pp_buf_mgr_put_buf(void *handle, uint32_t identity, uint32_t index, uint32_t frame,
                       struct timeval timestamp)
{
    return return_buffer(handle, identity, index, frame, timestamp, VIDIOC_MSM_BUF_MNGR_PUT_BUF);
}

int pp_buf_mgr_buf_done(void *handle, uint32_t identity, uint32_t index, uint32_t frame,
                        struct timeval timestamp)
{
    return return_buffer(handle, identity, index, frame, timestamp, VIDIOC_MSM_BUF_MNGR_BUF_DONE);
}
