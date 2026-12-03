#include "echo.pb.h"
#include "port.hpp"
#include "zenrpc/frame.hpp"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {

using Clock = std::chrono::steady_clock;
using Milliseconds = std::chrono::milliseconds;

class Socket {
public:
    Socket() : fd_(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)) {
        if (fd_ < 0) {
            throw std::system_error(errno, std::generic_category(), "socket");
        }
    }
    ~Socket() { ::close(fd_); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    int fd() const { return fd_; }

private:
    int fd_;
};

Milliseconds remaining_time(Clock::time_point deadline) {
    const auto remaining = deadline - Clock::now();
    if (remaining <= Clock::duration::zero()) {
        throw std::runtime_error("RPC timed out");
    }
    return std::chrono::ceil<Milliseconds>(remaining);
}

void wait_for_io(int fd, short events, Clock::time_point deadline) {
    pollfd descriptor{fd, events, 0};
    for (;;) {
        const int ready = ::poll(&descriptor, 1, static_cast<int>(remaining_time(deadline).count()));
        if (ready > 0) {
            // Let the socket operation below report EOF or the pending socket error.
            return;
        }
        if (ready == 0) {
            throw std::runtime_error("RPC timed out");
        }
        if (errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), "poll");
        }
    }
}

void connect_to_server(int fd, std::uint16_t port, Milliseconds timeout) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    const auto deadline = Clock::now() + timeout;
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0) {
        return;
    }
    if (errno != EINPROGRESS && errno != EINTR) {
        throw std::system_error(errno, std::generic_category(), "connect");
    }

    wait_for_io(fd, POLLOUT, deadline);
    remaining_time(deadline);
    int error = 0;
    socklen_t size = sizeof(error);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0) {
        throw std::system_error(errno, std::generic_category(), "getsockopt");
    }
    if (error != 0) {
        throw std::system_error(error, std::generic_category(), "connect");
    }
}

[[noreturn]] void throw_socket_error(int error, const char* operation) {
    if (error == ECONNRESET || error == EPIPE || error == ENOTCONN) {
        throw std::runtime_error("server disconnected during RPC");
    }
    throw std::system_error(error, std::generic_category(), operation);
}

void send_all(int fd, std::string_view bytes, Clock::time_point deadline) {
    while (!bytes.empty()) {
        remaining_time(deadline);
        const auto sent = ::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
        if (sent < 0) {
            const int error = errno;
            if (error == EINTR) {
                continue;
            }
            if (error == EAGAIN || error == EWOULDBLOCK) {
                wait_for_io(fd, POLLOUT, deadline);
                continue;
            }
            throw_socket_error(error, "send");
        }
        if (sent == 0) {
            throw std::runtime_error("server disconnected during RPC");
        }
        bytes.remove_prefix(static_cast<std::size_t>(sent));
    }
}

zenrpc::demo::RpcResponse receive_response(int fd, std::uint32_t request_id,
                                          Clock::time_point deadline) {
    std::string input;
    char chunk[4096];
    for (;;) {
        remaining_time(deadline);
        const auto received = ::recv(fd, chunk, sizeof(chunk), 0);
        if (received < 0) {
            const int error = errno;
            if (error == EINTR) {
                continue;
            }
            if (error == EAGAIN || error == EWOULDBLOCK) {
                wait_for_io(fd, POLLIN, deadline);
                continue;
            }
            throw_socket_error(error, "recv");
        }
        if (received == 0) {
            throw std::runtime_error("server disconnected before the complete response arrived");
        }

        remaining_time(deadline);
        input.append(chunk, static_cast<std::size_t>(received));
        const auto frame = zenrpc::decode_frame(input);
        if (frame.status == zenrpc::DecodeStatus::incomplete) {
            continue;
        }
        if (frame.status == zenrpc::DecodeStatus::invalid ||
            frame.frame.type != zenrpc::MessageType::response ||
            frame.consumed != input.size()) {
            throw std::runtime_error("unexpected response frame");
        }
        if (frame.frame.request_id != request_id) {
            throw std::runtime_error("response request ID mismatch: expected " +
                                     std::to_string(request_id) + ", received " +
                                     std::to_string(frame.frame.request_id));
        }

        zenrpc::demo::RpcResponse response;
        if (!response.ParseFromArray(frame.frame.payload.data(),
                                     static_cast<int>(frame.frame.payload.size()))) {
            throw std::runtime_error("invalid Protobuf response");
        }
        return response;
    }
}

std::string echo(int fd, std::uint32_t request_id, std::string_view method,
                 std::string_view text, Milliseconds timeout) {
    using namespace zenrpc::demo;

    EchoRequest arguments;
    arguments.set_text(text.data(), text.size());
    RpcRequest request;
    request.set_service("zenrpc.demo.EchoService");
    request.set_method(method.data(), method.size());
    arguments.SerializeToString(request.mutable_arguments());

    const auto payload = request.SerializeAsString();
    const auto bytes = zenrpc::encode_frame({zenrpc::MessageType::request, request_id, payload});
    const auto deadline = Clock::now() + timeout;
    send_all(fd, bytes, deadline);
    const auto response = receive_response(fd, request_id, deadline);
    switch (response.status()) {
        case RpcResponse::OK:
            break;
        case RpcResponse::UNKNOWN_METHOD:
            throw std::runtime_error("Echo RPC returned UNKNOWN_METHOD");
        case RpcResponse::INVALID_REQUEST:
            throw std::runtime_error("Echo RPC returned INVALID_REQUEST");
        case RpcResponse::STATUS_UNSPECIFIED:
            throw std::runtime_error("invalid RPC response status: STATUS_UNSPECIFIED");
        default:
            throw std::runtime_error("unknown RPC response status: " +
                                     std::to_string(static_cast<int>(response.status())));
    }

    EchoReply reply;
    if (!reply.ParseFromString(response.result())) {
        throw std::runtime_error("invalid Protobuf Echo result");
    }
    return reply.text();
}

int parse_timeout(std::string_view text) {
    int timeout = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, timeout);
    return parsed.ec == std::errc{} && parsed.ptr == end && timeout > 0 ? timeout : 0;
}

}  // namespace

int main(int argc, char** argv) {
    int port_index = 1;
    int timeout_ms = 3000;
    std::string_view method = "Echo";
    while (argc > port_index + 1) {
        const std::string_view option = argv[port_index];
        const std::string_view value = argv[port_index + 1];
        if (option == "--timeout-ms") {
            timeout_ms = parse_timeout(value);
        } else if (option == "--method") {
            method = value;
        } else {
            break;
        }
        port_index += 2;
        if (timeout_ms == 0 || method.empty()) {
            break;
        }
    }

    const auto port = argc > port_index + 1 ? zenrpc::demo::parse_port(argv[port_index])
                                           : std::uint16_t{0};
    if (port == 0 || timeout_ms == 0 || method.empty()) {
        std::cerr << "Usage: zenrpc_client [--timeout-ms MILLISECONDS] [--method METHOD] "
                     "PORT TEXT [TEXT ...]\n";
        return 1;
    }

    try {
        const Milliseconds timeout{timeout_ms};
        Socket socket;
        connect_to_server(socket.fd(), port, timeout);
        std::uint32_t request_id = 1;
        for (int index = port_index + 1; index < argc; ++index) {
            std::cout << echo(socket.fd(), request_id, method, argv[index], timeout) << '\n';
            ++request_id;
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
