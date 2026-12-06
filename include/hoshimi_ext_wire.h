#pragma once

#include <stdint.h>

namespace hoshimi::wire {

inline constexpr uint16_t kWireVersion = 1;
inline constexpr uint16_t kHello = 1;
inline constexpr uint16_t kStart = 2;
inline constexpr uint16_t kStop = 3;
inline constexpr uint16_t kStatus = 4;
inline constexpr uint16_t kReply = 5;
inline constexpr uint16_t kEvent = 6;
inline constexpr uint16_t kError = 7;
inline constexpr uint32_t kMaxPayload = 8192;
inline constexpr uint32_t kCapacity = 256;
inline constexpr uint32_t kTextLimit = 768;
inline constexpr uint32_t kLuaErrorLimit = 1024;
inline constexpr uint32_t kNativeLogLimit = 1024;

struct Header {
    uint32_t size;
    uint16_t version;
    uint16_t kind;
    uint64_t request_id;
};
static_assert(sizeof(Header) == 16);

} // namespace hoshimi::wire
