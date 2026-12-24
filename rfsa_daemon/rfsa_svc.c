// SPDX-License-Identifier: GPL-2.0-only
/*
 * The modem uses RFSA GET_BUFF_ADDR to locate the buffers shared by
 * msm_sharedmem. The kernel owns both allocations for the lifetime of the
 * device. Only rmt_storage needs to map their contents.
 */

#include <android/log.h>
#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <linux/qrtr.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "rfsa_daemon", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "rfsa_daemon", __VA_ARGS__)

#define RFSA_SERVICE_ID 0x1c
#define RFSA_VERSION 1
#define RFSA_INSTANCE 1
#define RFSA_GET_BUFF_ADDR 0x23
#define QMI_ERR_INVALID_ARG 0x30

struct region {
    const char *name;
    uint32_t client;
    uint64_t address;
    uint64_t size;
};

static struct region regions[] = {
    {.name = "rmtfs", .client = 1},
    {.name = "oembackup", .client = 4},
};

static bool read_attr(const char *device, const char *attr, char *buf, size_t len) {
    char path[128];
    int n = snprintf(path, sizeof(path), "/sys/class/uio/%s/%s", device, attr);
    if (n < 0 || (size_t)n >= sizeof(path)) return false;

    FILE *file = fopen(path, "re");
    if (!file) return false;
    bool ok = fgets(buf, len, file) != NULL;
    fclose(file);
    if (ok) buf[strcspn(buf, "\n")] = '\0';
    return ok;
}

static uint64_t read_map(const char *device, const char *attr) {
    char value[32], *end;
    if (!read_attr(device, attr, value, sizeof(value))) return 0;

    errno = 0;
    uint64_t result = strtoull(value, &end, 0);
    return errno || *end ? 0 : result;
}

static bool find_regions(void) {
    DIR *dir = opendir("/sys/class/uio");
    if (!dir) {
        LOGE("Cannot open UIO class: %s", strerror(errno));
        return false;
    }

    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *device = entry->d_name;
        char name[32];
        if (strncmp(device, "uio", 3) || !read_attr(device, "name", name, sizeof(name)))
            continue;

        for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); i++) {
            if (strcmp(name, regions[i].name)) continue;
            regions[i].address = read_map(device, "maps/map0/addr");
            regions[i].size = read_map(device, "maps/map0/size");
        }
    }
    closedir(dir);

    for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); i++) {
        if (!regions[i].address || !regions[i].size) {
            LOGE("Missing UIO map for %s", regions[i].name);
            return false;
        }
    }
    return true;
}

/* QMI wire layout from drivers/uio/msm_sharedmem/remote_filesystem_access_v01.c. */
struct qmi_header {
    uint8_t type;
    uint16_t transaction;
    uint16_t message;
    uint16_t length;
} __attribute__((packed));

struct tlv {
    uint8_t tag;
    uint16_t length;
} __attribute__((packed));

struct request {
    struct qmi_header header;
    struct {
        struct tlv field;
        uint32_t value;
    } __attribute__((packed)) args[2];
} __attribute__((packed));

struct response {
    struct qmi_header header;
    struct tlv status;
    uint16_t result;
    uint16_t error;
    struct tlv buffer;
    uint64_t address;
} __attribute__((packed));

_Static_assert(sizeof(struct request) == 7 + 14, "RFSA request size");
_Static_assert(sizeof(struct response) == 7 + 18, "RFSA response size");

static size_t get_buffer(const struct request *req, struct response *resp) {
    if (req->header.type != 0 || le16toh(req->header.message) != RFSA_GET_BUFF_ADDR ||
        le16toh(req->header.length) != sizeof(*req) - sizeof(req->header))
        return 0;

    uint32_t client = 0, size = 0;
    for (size_t i = 0; i < 2; i++) {
        if (le16toh(req->args[i].field.length) != sizeof(uint32_t)) return 0;
        if (req->args[i].field.tag == 1) client = le32toh(req->args[i].value);
        if (req->args[i].field.tag == 2) size = le32toh(req->args[i].value);
    }

    *resp = (struct response){
        .header = {2, req->header.transaction, req->header.message, htole16(7)},
        .status = {2, htole16(4)},
        .result = htole16(1),
        .error = htole16(QMI_ERR_INVALID_ARG),
    };
    for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); i++) {
        const struct region *region = &regions[i];
        if (client != region->client || !size || size > region->size) continue;

        LOGI("GET_BUFF_ADDR for %s (%u bytes)", region->name, size);
        resp->header.length = htole16(18);
        resp->result = 0;
        resp->error = 0;
        resp->buffer = (struct tlv){0x10, htole16(sizeof(region->address))};
        resp->address = htole64(region->address);
        return sizeof(*resp);
    }
    LOGE("Invalid GET_BUFF_ADDR client %u size %u", client, size);
    return sizeof(resp->header) + le16toh(resp->header.length);
}

static int serve(int fd) {
    struct sockaddr_qrtr local;
    socklen_t len = sizeof(local);
    /* Obtain the local node ID and bind an ephemeral service port. */
    if (getsockname(fd, (struct sockaddr *)&local, &len) < 0 ||
        bind(fd, (struct sockaddr *)&local, len) < 0 ||
        getsockname(fd, (struct sockaddr *)&local, &len) < 0)
        return -1;

    struct sockaddr_qrtr ns = local;
    ns.sq_port = QRTR_PORT_CTRL;
    struct qrtr_ctrl_pkt announce = {
        .cmd = htole32(QRTR_TYPE_NEW_SERVER),
        .server = {
            .service = htole32(RFSA_SERVICE_ID),
            .instance = htole32((RFSA_INSTANCE << 8) | RFSA_VERSION),
            .node = htole32(local.sq_node),
            .port = htole32(local.sq_port),
        },
    };
    if (sendto(fd, &announce, sizeof(announce), 0, (struct sockaddr *)&ns, len) < 0)
        return -1;
    LOGI("Registered RFSA service on QRTR");

    for (;;) {
        struct sockaddr_qrtr peer;
        struct request req;
        struct iovec iov = {&req, sizeof(req)};
        struct msghdr msg = {
            .msg_name = &peer, .msg_namelen = sizeof(peer), .msg_iov = &iov, .msg_iovlen = 1,
        };
        ssize_t n = TEMP_FAILURE_RETRY(recvmsg(fd, &msg, 0));
        if (n < 0) return -1;
        if (n != sizeof(req) || (msg.msg_flags & MSG_TRUNC) ||
            peer.sq_port == QRTR_PORT_CTRL || peer.sq_node == local.sq_node)
            continue;

        struct response resp;
        size_t size = get_buffer(&req, &resp);
        if (size && sendto(fd, &resp, size, 0, (struct sockaddr *)&peer, sizeof(peer)) < 0)
            LOGE("Cannot send RFSA response: %s", strerror(errno));
    }
}

int main(void) {
    if (!find_regions()) return EXIT_FAILURE;

    for (;;) {
        int fd = socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            LOGE("Cannot open QRTR socket: %s", strerror(errno));
            return EXIT_FAILURE;
        }
        serve(fd);
        int error = errno;
        close(fd);
        /* The kernel resets all ports when the QRTR name server restarts. */
        if (error != ENETRESET) {
            LOGE("QRTR service failed: %s", strerror(error));
            return EXIT_FAILURE;
        }
    }
}
