// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <android-base/unique_fd.h>
#include <string.h>

#include <cstddef>
#include <cstdint>

struct QSEECom_handle;

namespace oppo::fingerprint {

inline void clearMemory(void* ptr, size_t size) {
    memset_explicit(ptr, 0, size);
}

// The client serializes requests to a given trusted application.
class Qsee {
  public:
    Qsee() = default;
    ~Qsee();
    Qsee(const Qsee&) = delete;
    Qsee& operator=(const Qsee&) = delete;

    int start(const char* name, uint32_t bytes);
    int send(const void* request, uint32_t requestSize, void* response, uint32_t responseSize);
    int sendModified(const void* request, uint32_t requestSize, void* response,
                     uint32_t responseSize, int fd, uint32_t offset);

  private:
    QSEECom_handle* handle_ = nullptr;
    uint32_t size_ = 0;
};

class IonBuffer {
  public:
    IonBuffer() = default;
    ~IonBuffer();
    IonBuffer(const IonBuffer&) = delete;
    IonBuffer& operator=(const IonBuffer&) = delete;

    int allocate(size_t length);
    uint8_t* data() const { return data_; }
    size_t size() const { return size_; }
    int fd() const { return fd_.get(); }

  private:
    android::base::unique_fd fd_;
    uint8_t* data_ = nullptr;
    size_t size_ = 0;
};

struct EnvelopeHeader {
    int32_t status;
    uint32_t offset;
    uint32_t length;
};

// Pass the opaque Keymaster envelope on to the sensor TA. The caller clears
// the destination after the TA has consumed it.
int keymasterEnvelope(uint8_t* data, size_t size);

}  // namespace oppo::fingerprint
