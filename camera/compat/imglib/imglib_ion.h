// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <stdint.h>

// Private 32-bit ION ABI of the stock libmmcamera_imglib.
struct img_allocation {
    uint32_t len;
    uint32_t align;
    uint32_t heap_id_mask;
    uint32_t flags;
    int handle;
};

struct img_fd {
    int handle;
    int fd;
};

struct img_flush {
    int handle;
    int fd;
    void *vaddr;
    uint32_t offset;
    uint32_t length;
};

struct img_custom {
    uint32_t cmd;
    struct img_flush *flush;
};

int imion(int fd, unsigned int request, void *arg);
