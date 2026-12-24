// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <pthread.h>

#include "pp_native_buffer.h"

// Only the leading fields used by PP are described here. MCT owns the
// stream, mapped buffers and list nodes, including their remaining fields.
struct mct_list {
    void *data;
};

typedef int (*mct_match)(void *, void *);
struct mct_list *mct_list_find_custom(struct mct_list *head, void *key, mct_match match);
struct mct_list *mct_list_append(struct mct_list *head, void *data, void *parent, mct_match match);

struct pp_stream {
    uint32_t identity;
    cam_stream_type_t type;
    cam_format_t format;
    cam_dimension_t size;
    cam_stream_buf_plane_info_t layout;
    cam_streaming_mode_t mode;
    int burst;
    cam_stream_user_buf_info_t batch;
    struct mct_list *buffers;
};

struct pp_mapping {
    uint32_t index;
    uint32_t plane_count;
    size_t size;
    cam_mapping_buf_type type;
    int common_fd;
    int container_fd;
    void *first_plane;
};

void *pp_buf_mgr_open(void);
int pp_buf_mgr_close(void *handle);
struct pp_mapping *pp_buf_mgr_get_buf(void *handle, const struct pp_stream *stream);
struct pp_mapping *pp_buf_mgr_get_buf_info(void *handle, uint32_t index,
                                           const struct pp_stream *stream);
int pp_buf_mgr_get_vaddr(void *handle, uint32_t index, const struct pp_stream *stream,
                         void **address);
int pp_buf_mgr_put_buf(void *handle, uint32_t identity, uint32_t index, uint32_t frame,
                       struct timeval timestamp);
int pp_buf_mgr_buf_done(void *handle, uint32_t identity, uint32_t index, uint32_t frame,
                        struct timeval timestamp);

// The 32-bit CPP and C2D modules embed these records in their own storage.
enum { PP_QUEUES = 6, PP_FRAMES = 10 };

struct pp_queue {
    uint32_t session;
    uint32_t stream;
    uint32_t active;
    uint32_t count;
    struct camera_frame_buffer frames[PP_FRAMES];
    pthread_mutex_t reserved_lock;
};

struct pp_native {
    pthread_mutex_t lock;
    pthread_mutex_t reserved_request_lock;
    uint32_t refs;
    int ion_fd;
    uint32_t reserved_handle;
    struct pp_queue queues[PP_QUEUES];
    uint32_t client;
};

int pp_native_buf_mgr_init(struct pp_native *manager, uint32_t client);
void pp_native_buf_mgr_deinit(struct pp_native *manager);
struct pp_queue *pp_native_buf_mgr_find_queue(struct pp_native *manager, uint32_t session,
                                              uint32_t stream);
void pp_native_buf_mgr_free_queue(struct pp_native *manager, uint32_t session, uint32_t stream);
int pp_native_buf_mgr_allocate_buff(struct pp_native *manager, uint32_t count, uint32_t session,
                                    uint32_t stream, const cam_frame_len_offset_t *layout,
                                    uint32_t cached);
int pp_native_buf_mgr_free_buff(struct pp_native *manager, uint32_t session, uint32_t stream,
                                uint32_t index);
int pp_native_manager_get_bufs(struct pp_native *manager, uint32_t count, uint32_t session,
                               uint32_t stream, struct mct_list **list);
int pp_native_manager_put_buf(struct pp_native *manager, uint32_t session, uint32_t stream,
                              uint32_t index);
struct camera_frame_buffer *pp_native_buf_manage_get_buf_info(struct pp_native *manager,
                                                              uint32_t session, uint32_t stream,
                                                              uint32_t index);
