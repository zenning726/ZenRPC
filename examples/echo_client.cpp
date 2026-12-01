#include "echo.pb.h"
#include "port.hpp"
#include "zenrpc/frame.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {

class Socket {
public:
    Socket() : fd_(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)) {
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

void send_all(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const auto sent = ::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::system_error(errno, std::generic_category(), "send");
        }
        if (sent == 0) {
            throw std::runtime_error("socket stopped accepting data");
        }
        bytes.remove_prefix(static_cast<std::size_t>(sent));
    }
}

zenrpc::demo::RpcResponse receive_response(int fd, std::uint32_t request_id) {
    std::string input;
    char chunk[4096];
    for (;;) {
        const auto received = ::recv(fd, chunk, sizeof(chunk), 0);
        if (received < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::system_error(errno, std::generic_category(), "recv");
        }
        if (received == 0) {
            throw std::runtime_error("server disconnected before sending a response");
        }

        input.append(chunk, static_cast<std::size_t>(received));
        const auto frame = zenrpc::decode_frame(input);
        if (frame.status == zenrpc::DecodeStatus::incomplete) {
            continue;
        }
        if (frame.status == zenrpc::DecodeStatus::invalid ||
            frame.frame.type != zenrpc::MessageType::response ||
            frame.frame.request_id != request_id || frame.consumed != input.size()) {
            throw std::runtime_error("unexpected response frame");
        }

        zenrpc::demo::RpcResponse response;
        if (!response.ParseFromArray(frame.frame.payload.data(),
                                     static_cast<int>(frame.frame.payload.size()))) {
            throw std::runtime_error("invalid Protobuf response");
        }
        return response;
    }
}

}  // namespace

int main(int argc, char** argv) {
    using namespace zenrpc::demo;
    const auto port = argc == 3 ? parse_port(argv[1]) : std::uint16_t{0};
    if (port == 0) {
        std::cerr << "Usage: zenrpc_client PORT TEXT\n";
        return 1;
    }

    try {
        EchoRequest arguments;
        arguments.set_text(argv[2]);
        RpcRequest request;
        request.set_service("zenrpc.demo.EchoService");
        request.set_method("Echo");
        arguments.SerializeToString(request.mutable_arguments());

        constexpr std::uint32_t request_id = 1;
        const auto payload = request.SerializeAsString();
        const auto bytes = zenrpc::encode_frame({zenrpc::MessageType::request, request_id, payload});

        Socket socket;
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(socket.fd(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
            throw std::system_error(errno, std::generic_category(), "connect");
        }
        send_all(socket.fd(), bytes);

        const auto response = receive_response(socket.fd(), request_id);
        EchoReply reply;
        if (response.status() != RpcResponse::OK || !reply.ParseFromString(response.result())) {
            throw std::runtime_error("Echo RPC failed");
        }
        std::cout << reply.text() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
