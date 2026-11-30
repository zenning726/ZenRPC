#include "zenrpc/frame.hpp"

#include <stdexcept>

namespace zenrpc {
namespace {

constexpr std::string_view magic = "ZENR";
constexpr char protocol_version = 1;
constexpr std::size_t version_offset = 4;
constexpr std::size_t type_offset = 5;
constexpr std::size_t reserved_offset = 6;
constexpr std::size_t request_id_offset = 8;
constexpr std::size_t payload_size_offset = 12;

bool is_known_type(MessageType type) noexcept {
    return type == MessageType::request || type == MessageType::response;
}

void write_u32(std::string& bytes, std::size_t offset, std::uint32_t value) noexcept {
    auto* output = reinterpret_cast<unsigned char*>(bytes.data() + offset);
    output[0] = static_cast<unsigned char>(value >> 24);
    output[1] = static_cast<unsigned char>(value >> 16);
    output[2] = static_cast<unsigned char>(value >> 8);
    output[3] = static_cast<unsigned char>(value);
}

std::uint32_t read_u32(std::string_view bytes, std::size_t offset) noexcept {
    const auto* input = reinterpret_cast<const unsigned char*>(bytes.data() + offset);
    return (std::uint32_t{input[0]} << 24) |
           (std::uint32_t{input[1]} << 16) |
           (std::uint32_t{input[2]} << 8) |
           std::uint32_t{input[3]};
}

}  // namespace

std::string encode_frame(FrameView frame) {
    if (!is_known_type(frame.type)) {
        throw std::invalid_argument("unknown RPC message type");
    }
    if (frame.payload.size() > max_payload_size) {
        throw std::length_error("RPC frame payload exceeds the size limit");
    }

    std::string bytes(frame_header_size, '\0');
    bytes.replace(0, magic.size(), magic);
    bytes[version_offset] = protocol_version;
    bytes[type_offset] = static_cast<char>(frame.type);
    write_u32(bytes, request_id_offset, frame.request_id);
    write_u32(bytes, payload_size_offset, static_cast<std::uint32_t>(frame.payload.size()));
    if (!frame.payload.empty()) {
        bytes.append(frame.payload);
    }
    return bytes;
}

DecodeResult decode_frame(std::string_view bytes) noexcept {
    if (bytes.size() < frame_header_size) {
        return {DecodeStatus::incomplete, 0, {}};
    }

    const auto type = static_cast<MessageType>(bytes[type_offset]);
    if (bytes.substr(0, magic.size()) != magic || bytes[version_offset] != protocol_version ||
        !is_known_type(type) || bytes[reserved_offset] != '\0' ||
        bytes[reserved_offset + 1] != '\0') {
        return {DecodeStatus::invalid, 0, {}};
    }

    const auto payload_size = read_u32(bytes, payload_size_offset);
    if (payload_size > max_payload_size) {
        return {DecodeStatus::invalid, 0, {}};
    }
    if (bytes.size() - frame_header_size < payload_size) {
        return {DecodeStatus::incomplete, 0, {}};
    }

    return {
        DecodeStatus::complete,
        frame_header_size + payload_size,
        {type, read_u32(bytes, request_id_offset), bytes.substr(frame_header_size, payload_size)},
    };
}

}  // namespace zenrpc
