#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace zenrpc {

inline constexpr std::size_t frame_header_size = 16;
inline constexpr std::size_t max_payload_size = 1024 * 1024;

enum class MessageType : std::uint8_t {
    request = 1,
    response = 2,
};

struct FrameView {
    MessageType type = MessageType::request;
    std::uint32_t request_id = 0;
    std::string_view payload;
};

enum class DecodeStatus {
    incomplete,
    invalid,
    complete,
};

struct DecodeResult {
    DecodeStatus status;
    std::size_t consumed = 0;
    FrameView frame;  // Valid only when status is complete.
};

// Throws std::invalid_argument for an unknown type and std::length_error for an oversized payload.
std::string encode_frame(FrameView frame);

// Reads at most one frame. The caller must keep bytes alive and unchanged while using the payload view.
// Incomplete or invalid input consumes no bytes.
DecodeResult decode_frame(std::string_view bytes) noexcept;

}  // namespace zenrpc
