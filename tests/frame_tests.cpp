#include "zenrpc/frame.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using zenrpc::DecodeStatus;
using zenrpc::MessageType;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void wire_format() {
    const std::string_view payload{"A\0\xff", 3};
    const std::string_view expected{"ZENR\x01\x01\x00\x00"
                                    "\x89\xab\xcd\xef\x00\x00\x00\x03"
                                    "A\x00\xff", 19};

    const auto bytes = zenrpc::encode_frame({MessageType::request, 0x89abcdef, payload});
    require(bytes == expected, "incorrect wire byte order or binary payload");
    const auto decoded = zenrpc::decode_frame(expected);
    require(decoded.status == DecodeStatus::complete, "known frame was not accepted");
    require(decoded.consumed == expected.size(), "incorrect number of bytes consumed");
    require(decoded.frame.type == MessageType::request, "incorrect message type");
    require(decoded.frame.request_id == 0x89abcdef, "incorrect request ID");
    require(decoded.frame.payload == payload, "incorrect decoded payload");
}

void empty_payload() {
    const auto bytes = zenrpc::encode_frame({MessageType::response, 0, {}});
    const auto decoded = zenrpc::decode_frame(bytes);
    require(decoded.status == DecodeStatus::complete, "empty payload was rejected");
    require(decoded.consumed == zenrpc::frame_header_size, "incorrect empty frame size");
    require(decoded.frame.type == MessageType::response, "incorrect response type");
    require(decoded.frame.request_id == 0 && decoded.frame.payload.empty(), "wrong empty response");
}

void fragmented_frame() {
    const auto bytes = zenrpc::encode_frame({MessageType::request, 21, "ping"});
    const std::string_view stream{bytes};
    for (std::size_t split = 0; split < stream.size(); ++split) {
        const auto decoded = zenrpc::decode_frame(stream.substr(0, split));
        require(decoded.status == DecodeStatus::incomplete, "partial frame was not retained");
        require(decoded.consumed == 0, "partial frame consumed bytes");
    }

    std::string buffer;
    buffer.append(stream.substr(0, zenrpc::frame_header_size + 1));
    require(zenrpc::decode_frame(buffer).status == DecodeStatus::incomplete,
            "partial payload was accepted");
    buffer.append(stream.substr(zenrpc::frame_header_size + 1));
    const auto decoded = zenrpc::decode_frame(buffer);
    require(decoded.status == DecodeStatus::complete && decoded.frame.payload == "ping",
            "frame was not decoded after the remaining bytes arrived");
}

void consecutive_frames() {
    const auto first = zenrpc::encode_frame({MessageType::request, 1, "ping"});
    const auto second = zenrpc::encode_frame({MessageType::response, 2, "pong"});
    const std::string stream = first + second + first.substr(0, first.size() - 1);
    std::string_view pending{stream};

    const auto request = zenrpc::decode_frame(pending);
    require(request.status == DecodeStatus::complete && request.consumed == first.size(),
            "first frame boundary was lost");
    require(request.frame.request_id == 1 && request.frame.payload == "ping", "wrong first frame");
    pending.remove_prefix(request.consumed);

    const auto response = zenrpc::decode_frame(pending);
    require(response.status == DecodeStatus::complete && response.consumed == second.size(),
            "second frame boundary was lost");
    require(response.frame.request_id == 2 && response.frame.payload == "pong", "wrong second frame");
    pending.remove_prefix(response.consumed);

    const auto tail = zenrpc::decode_frame(pending);
    require(tail.status == DecodeStatus::incomplete && tail.consumed == 0, "partial tail was lost");
}

void invalid_header() {
    const auto bytes = zenrpc::encode_frame({MessageType::request, 1, {}});
    for (const std::size_t offset : {0u, 4u, 5u, 6u, 7u}) {
        auto altered = bytes;
        altered[offset] = 3;
        const auto decoded = zenrpc::decode_frame(altered);
        require(decoded.status == DecodeStatus::invalid && decoded.consumed == 0,
                "invalid magic, version, type, or reserved field was accepted");
    }
}

void payload_limits() {
    std::string payload(zenrpc::max_payload_size, 'x');
    auto bytes = zenrpc::encode_frame({MessageType::request, 7, payload});
    const auto decoded = zenrpc::decode_frame(bytes);
    require(decoded.status == DecodeStatus::complete && decoded.frame.payload == payload,
            "maximum-size payload was rejected");

    bytes.resize(zenrpc::frame_header_size);
    bytes[15] = 1;  // 1 MiB was encoded as 00 10 00 00.
    const auto oversized = zenrpc::decode_frame(bytes);
    require(oversized.status == DecodeStatus::invalid && oversized.consumed == 0,
            "oversized frame was not rejected from its header alone");

    payload.push_back('x');
    try {
        static_cast<void>(zenrpc::encode_frame({MessageType::request, 7, payload}));
    } catch (const std::length_error&) {
        return;
    }
    throw std::runtime_error("encoder accepted an oversized payload");
}

void invalid_message_type() {
    try {
        static_cast<void>(zenrpc::encode_frame({static_cast<MessageType>(99), 1, {}}));
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("encoder accepted an unknown message type");
}

struct TestCase {
    std::string_view name;
    void (*run)();
};

constexpr TestCase test_cases[] = {
    {"wire_format", wire_format},
    {"empty_payload", empty_payload},
    {"fragmented_frame", fragmented_frame},
    {"consecutive_frames", consecutive_frames},
    {"invalid_header", invalid_header},
    {"payload_limits", payload_limits},
    {"invalid_message_type", invalid_message_type},
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Expected a single test case name\n";
        return 2;
    }

    for (const auto& test_case : test_cases) {
        if (test_case.name != argv[1]) {
            continue;
        }
        try {
            test_case.run();
            return 0;
        } catch (const std::exception& error) {
            std::cerr << test_case.name << ": " << error.what() << '\n';
            return 1;
        }
    }

    std::cerr << "Unknown test case " << argv[1] << '\n';
    return 2;
}
