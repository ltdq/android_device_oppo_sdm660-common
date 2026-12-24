// SPDX-License-Identifier: Apache-2.0

#include "pp_buf_mgr.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

_Static_assert(offsetof(struct camera_frame_buffer, busy) == 0x330, "PP busy flag");
_Static_assert(sizeof(struct camera_frame_buffer) == 0x334, "PP frame stride");
_Static_assert(offsetof(struct pp_queue, frames) == 0x10, "PP queue header");
_Static_assert(sizeof(struct pp_queue) == 0x201c, "PP queue stride");
_Static_assert(offsetof(struct pp_native, ion_fd) == 0xc, "PP allocator fd");
_Static_assert(offsetof(struct pp_native, queues) == 0x14, "PP queue array");
_Static_assert(offsetof(struct pp_native, client) == 0xc0bc, "PP client id");
_Static_assert(sizeof(struct pp_native) == 0xc0c0, "PP storage in CPP/C2D");

// CPP and C2D supply zeroed storage. Serialize first/last use, then let
// independent managers run concurrently. Never acquire lifecycle under lock.
static pthread_mutex_t lifecycle = PTHREAD_MUTEX_INITIALIZER;

static bool lock_manager(struct pp_native *manager)
{
    pthread_mutex_lock(&lifecycle);
    bool live = manager && manager->refs;
    if (live)
        pthread_mutex_lock(&manager->lock);
    pthread_mutex_unlock(&lifecycle);
    return live;
}

int pp_native_buf_mgr_init(struct pp_native *manager, uint32_t client)
{
    if (!manager)
        return 0;

    pthread_mutex_lock(&lifecycle);
    int success = 0;
    if (manager->refs) {
        if (manager->client == client && manager->refs < UINT32_MAX) {
            ++manager->refs;
            success = 1;
        }
    } else {
        int fd = open("/dev/ion", O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            memset(manager, 0, sizeof(*manager));
            if (pthread_mutex_init(&manager->lock, NULL) == 0) {
                manager->client = client;
                manager->ion_fd = fd;
                manager->refs = 1;
                success = 1;
            } else {
                close(fd);
            }
        }
    }
    pthread_mutex_unlock(&lifecycle);
    return success;
}

static bool allocated(const struct camera_frame_buffer *frame)
{
    return frame->allocations[0].length != 0;
}

static void release_queue(struct pp_native *manager, struct pp_queue *queue)
{
    for (unsigned i = 0; i < PP_FRAMES; ++i) {
        if (allocated(&queue->frames[i]))
            pp_deinit_native_buf(&queue->frames[i], manager->ion_fd);
    }
    queue->count = queue->active = queue->session = queue->stream = 0;
}

void pp_native_buf_mgr_deinit(struct pp_native *manager)
{
    pthread_mutex_lock(&lifecycle);
    if (manager && manager->refs && --manager->refs == 0) {
        pthread_mutex_lock(&manager->lock);
        for (unsigned i = 0; i < PP_QUEUES; ++i)
            release_queue(manager, &manager->queues[i]);
        close(manager->ion_fd);
        manager->ion_fd = -1;
        pthread_mutex_unlock(&manager->lock);
        pthread_mutex_destroy(&manager->lock);
    }
    pthread_mutex_unlock(&lifecycle);
}

// Match both halves of the identity before reserving an unused queue.
// Ordinary reads and releases must never consume a queue slot.
static struct pp_queue *lookup(struct pp_native *manager, uint32_t session, uint32_t stream,
                               bool reserve)
{
    struct pp_queue *available = NULL;
    for (unsigned i = 0; i < PP_QUEUES; ++i) {
        struct pp_queue *queue = &manager->queues[i];
        if (queue->active) {
            if (queue->session == session && queue->stream == stream)
                return queue;
        } else if (!available) {
            available = queue;
        }
    }
    if (!reserve || !available)
        return NULL;
    available->session = session;
    available->stream = stream;
    available->active = 1;
    return available;
}

struct pp_queue *pp_native_buf_mgr_find_queue(struct pp_native *manager, uint32_t session,
                                              uint32_t stream)
{
    if (!lock_manager(manager))
        return NULL;
    struct pp_queue *queue = lookup(manager, session, stream, true);
    pthread_mutex_unlock(&manager->lock);
    return queue;
}

void pp_native_buf_mgr_free_queue(struct pp_native *manager, uint32_t session, uint32_t stream)
{
    if (!lock_manager(manager))
        return;
    struct pp_queue *queue = lookup(manager, session, stream, false);
    if (queue)
        release_queue(manager, queue);
    pthread_mutex_unlock(&manager->lock);
}

int pp_native_buf_mgr_allocate_buff(struct pp_native *manager, uint32_t count, uint32_t session,
                                    uint32_t stream, const cam_frame_len_offset_t *layout,
                                    uint32_t cached)
{
    if (!layout || !count || count > PP_FRAMES || !lock_manager(manager))
        return -EINVAL;

    int result = 0;
    struct pp_queue *queue = lookup(manager, session, stream, true);
    if (!queue) {
        result = -ENOMEM;
    } else if (count > PP_FRAMES - queue->count) {
        result = -EINVAL;
    } else {
        // Frame pointers escape into MCT lists. Fill holes in place so a
        // single-buffer release cannot relocate another outstanding frame.
        struct camera_frame_buffer *added[PP_FRAMES];
        unsigned n = 0;
        for (unsigned i = 0; i < PP_FRAMES && n < count; ++i) {
            struct camera_frame_buffer *frame = &queue->frames[i];
            if (allocated(frame))
                continue;
            uint32_t index = (manager->client << 24) + (stream << 16) + i;
            if (pp_init_native_buffer(frame, manager->ion_fd, index, layout, cached) < 0)
                break;
            added[n++] = frame;
        }
        if (n == count) {
            queue->count += count;
        } else {
            while (n)
                pp_deinit_native_buf(added[--n], manager->ion_fd);
            if (!queue->count)
                release_queue(manager, queue);
            result = -EFAULT;
        }
    }
    pthread_mutex_unlock(&manager->lock);
    return result;
}

static struct camera_frame_buffer *find_frame(struct pp_queue *queue, uint32_t index)
{
    unsigned slot = index & 0xffff;
    if (!queue || slot >= PP_FRAMES)
        return NULL;
    struct camera_frame_buffer *frame = &queue->frames[slot];
    return allocated(frame) && frame->buffer.index == index ? frame : NULL;
}

int pp_native_buf_mgr_free_buff(struct pp_native *manager, uint32_t session, uint32_t stream,
                                uint32_t index)
{
    if (!lock_manager(manager))
        return -EINVAL;
    struct pp_queue *queue = lookup(manager, session, stream, false);
    struct camera_frame_buffer *frame = find_frame(queue, index);
    int result = -EFAULT;
    if (frame) {
        result = frame->busy ? -EBUSY : pp_deinit_native_buf(frame, manager->ion_fd);
        if (result == 0 && --queue->count == 0)
            release_queue(manager, queue);
    }
    pthread_mutex_unlock(&manager->lock);
    return result;
}

int pp_native_manager_get_bufs(struct pp_native *manager, uint32_t count, uint32_t session,
                               uint32_t stream, struct mct_list **list)
{
    if (!list || !lock_manager(manager))
        return -EINVAL;
    struct pp_queue *queue = lookup(manager, session, stream, false);
    int result = -EINVAL;
    if (queue && queue->count) {
        result = 0;
        for (unsigned i = 0; i < PP_FRAMES && (unsigned)result < count; ++i) {
            struct camera_frame_buffer *frame = &queue->frames[i];
            if (!allocated(frame) || frame->busy)
                continue;
            struct mct_list *head = mct_list_append(*list, frame, NULL, NULL);
            if (!head) {
                if (!result)
                    result = -ENOMEM;
                break;
            }
            *list = head;
            frame->busy = 1;
            ++result;
        }
    }
    pthread_mutex_unlock(&manager->lock);
    return result;
}

int pp_native_manager_put_buf(struct pp_native *manager, uint32_t session, uint32_t stream,
                              uint32_t index)
{
    if (!lock_manager(manager))
        return -EINVAL;
    struct pp_queue *queue = lookup(manager, session, stream, false);
    struct camera_frame_buffer *frame = find_frame(queue, index);
    if (frame)
        frame->busy = 0;
    pthread_mutex_unlock(&manager->lock);
    return frame ? 0 : -1;
}

struct camera_frame_buffer *pp_native_buf_manage_get_buf_info(struct pp_native *manager,
                                                              uint32_t session, uint32_t stream,
                                                              uint32_t index)
{
    if (!lock_manager(manager))
        return NULL;
    struct camera_frame_buffer *frame = find_frame(lookup(manager, session, stream, false), index);
    pthread_mutex_unlock(&manager->lock);
    return frame;
}
