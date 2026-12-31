// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "FingerprintQsee"
#include "Qsee.h"

#include <fcntl.h>
#include <linux/ion.h>
#include <linux/msm_ion.h>
#include <log/log.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <array>
#include <cerrno>

// SDM660 libQSEEComAPI client ABI. Only the shared memory pointer is public.
struct QSEECom_handle {
    unsigned char* ion_sbuffer;
};
struct QSEECom_ion_fd_info {
    struct {
        int32_t fd;
        uint32_t cmd_buf_offset;
    } data[4];
};
static_assert(sizeof(QSEECom_ion_fd_info) == 32);

extern "C" {
int QSEECom_start_app(QSEECom_handle**, const char*, const char*, uint32_t);
int QSEECom_shutdown_app(QSEECom_handle**);
int QSEECom_send_cmd(QSEECom_handle*, void*, uint32_t, void*, uint32_t);
int QSEECom_send_modified_cmd(QSEECom_handle*, void*, uint32_t, void*, uint32_t,
                              QSEECom_ion_fd_info*);
}

namespace oppo::fingerprint {

Qsee::~Qsee() {
    if (handle_) QSEECom_shutdown_app(&handle_);
}

int Qsee::start(const char* name, uint32_t bytes) {
    if (handle_ || !name || !bytes) return -EINVAL;
    const char* path =
        strcmp(name, "keymaster") == 0 ? "/vendor/firmware_mnt/image" : "/vendor/firmware";
    int rc = QSEECom_start_app(&handle_, path, name, bytes);
    if (rc || !handle_ || !handle_->ion_sbuffer) {
        ALOGE("Failed to start %s (%d)", name, rc);
        return rc ? rc : -EIO;
    }
    size_ = bytes;
    return 0;
}

int Qsee::send(const void* request, uint32_t requestSize, void* response, uint32_t responseSize) {
    return sendModified(request, requestSize, response, responseSize, -1, 0);
}

int Qsee::sendModified(const void* request, uint32_t requestSize, void* response,
                       uint32_t responseSize, int fd, uint32_t offset) {
    if (!handle_ || !request || !requestSize || !response || !responseSize) return -EINVAL;
    const auto align = [](uint64_t n) { return (n + 63) & ~uint64_t{63}; };
    if (align(requestSize) + align(responseSize) > size_) return -EMSGSIZE;
    const uint32_t tx = align(requestSize);
    const uint32_t rx = align(responseSize);
    if (fd >= 0 && (requestSize < 4 || offset > requestSize - 4)) return -EINVAL;
    auto* buf = handle_->ion_sbuffer;
    memset(buf, 0, tx + rx);
    memcpy(buf, request, requestSize);
    int rc;
    if (fd < 0) {
        rc = QSEECom_send_cmd(handle_, buf, tx, buf + tx, rx);
    } else {
        QSEECom_ion_fd_info info{};
        info.data[0] = {fd, offset};
        rc = QSEECom_send_modified_cmd(handle_, buf, tx, buf + tx, rx, &info);
    }
    if (!rc) memcpy(response, buf + tx, responseSize);
    clearMemory(buf, tx + rx);
    return rc;
}

IonBuffer::~IonBuffer() {
    if (data_) {
        clearMemory(data_, size_);
        munmap(data_, size_);
    }
}

int IonBuffer::allocate(size_t length) {
    if (data_ || !length || length > UINT32_MAX - 4095) return -EINVAL;
    android::base::unique_fd ion(open("/dev/ion", O_RDONLY | O_CLOEXEC));
    if (ion < 0) return -errno;
    // The TA maps the fd directly. Use the uncached QSECOM heap on both models.
    ion_allocation_data req{};
    req.len = (length + 4095) & ~size_t{4095};
    req.heap_id_mask = ION_HEAP(ION_QSECOM_HEAP_ID);
    static_assert(ION_IOC_ALLOC == 0xc0184900, "Expected the fd-based ION UAPI");
    if (TEMP_FAILURE_RETRY(ioctl(ion.get(), ION_IOC_ALLOC, &req)) < 0) return -errno;
    fd_.reset(req.fd);
    void* addr = mmap(nullptr, req.len, PROT_READ | PROT_WRITE, MAP_SHARED, fd_.get(), 0);
    if (addr == MAP_FAILED) {
        int rc = -errno;
        fd_.reset();
        return rc;
    }
    data_ = static_cast<uint8_t*>(addr);
    size_ = req.len;
    return 0;
}

int keymasterEnvelope(uint8_t* data, size_t size) {
    Qsee km;
    if (km.start("keymaster", 1024)) return -ENODEV;
    const uint32_t request[] = {0x205, 2};  // Encapsulated fingerprint authentication material.
    std::array<uint8_t, 960> response{};
    if (!data || size < sizeof(EnvelopeHeader) || size > response.size()) return -EINVAL;
    int rc = km.send(request, sizeof(request), response.data(), response.size());
    if (!rc) {
        EnvelopeHeader header;
        memcpy(&header, response.data(), sizeof(header));
        if (header.status || header.offset < sizeof(header) || header.offset > size ||
            !header.length || header.length > size - header.offset) {
            rc = -EPROTO;
        } else {
            memcpy(data, response.data(), size);
        }
    }
    clearMemory(response.data(), response.size());
    return rc;
}

}  // namespace oppo::fingerprint
