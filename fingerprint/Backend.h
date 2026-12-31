// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cerrno>
#include <cstdint>
#include <string>
#include <vector>

namespace oppo::fingerprint {

using Token = std::array<uint8_t, 69>;

// Operations must be serialized. The sensor can call back synchronously, or
// from its own worker thread. Queue events before issuing further commands.
class Backend {
  public:
    class Listener {
      public:
        virtual void onAcquired(int32_t acquired) = 0;
        virtual void onInteraction() = 0;
        virtual void onError(int32_t error) = 0;
        virtual void onEnrollResult(uint32_t gid, uint32_t fid, uint32_t remaining) = 0;
        virtual void onAuthenticated(uint32_t gid, uint32_t fid, const Token& token) = 0;
        virtual void onRemoved(uint32_t gid, uint32_t fid, uint32_t remaining) = 0;

      protected:
        virtual ~Listener() = default;
    };

    // The sensor workers, listener and backend live for the service lifetime.
    static Backend* open(Listener& listener);
    virtual bool isFront() const = 0;
    virtual bool isGoodix() const = 0;
    virtual int setActiveGroup(uint32_t gid, const char* path) = 0;
    virtual uint64_t preEnroll() = 0;
    virtual int enroll(const Token& token, uint32_t gid, uint32_t timeoutSec) = 0;
    virtual int postEnroll() = 0;
    virtual uint64_t getAuthenticatorId() = 0;
    virtual int authenticate(uint64_t operationId, uint32_t gid) = 0;
    virtual bool supportsDetection() const { return false; }
    virtual int detectInteraction() { return -EOPNOTSUPP; }
    virtual void setDisplayOff(bool) {}
    virtual int cancel() = 0;
    virtual int enumerate(uint32_t gid, std::vector<int32_t>* ids) = 0;
    virtual int remove(uint32_t gid, uint32_t fid) = 0;

  protected:
    virtual ~Backend() = default;
};

Backend* openFpc(Backend::Listener& listener, const std::string& sensor);
Backend* openGoodix(Backend::Listener& listener, const std::string& sensor);

}  // namespace oppo::fingerprint
