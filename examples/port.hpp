#pragma once

#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace zenrpc::demo {

inline std::uint16_t parse_port(std::string_view text) {
    unsigned port = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, port);
    if (parsed.ec != std::errc{} || parsed.ptr != end || port == 0 || port > 65535) {
        return 0;
    }
    return static_cast<std::uint16_t>(port);
}

}  // namespace zenrpc::demo
