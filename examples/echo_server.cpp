#include "echo.pb.h"
#include "port.hpp"
#include "zenrpc/frame.hpp"

#include <muduo/net/Buffer.h>
#include <muduo/net/EventLoop.h>
#include <muduo/net/TcpConnection.h>
#include <muduo/net/TcpServer.h>

#include <iostream>
#include <string_view>

namespace {

zenrpc::demo::RpcResponse dispatch(std::string_view payload) {
    using namespace zenrpc::demo;

    RpcRequest request;
    RpcResponse response;
    if (!request.ParseFromArray(payload.data(), static_cast<int>(payload.size())) ||
        request.service().empty() || request.method().empty()) {
        response.set_status(RpcResponse::INVALID_REQUEST);
        return response;
    }
    if (request.service() != "zenrpc.demo.EchoService" || request.method() != "Echo") {
        response.set_status(RpcResponse::UNKNOWN_METHOD);
        return response;
    }

    EchoRequest arguments;
    if (!arguments.ParseFromString(request.arguments())) {
        response.set_status(RpcResponse::INVALID_REQUEST);
        return response;
    }

    EchoReply reply;
    reply.set_text(arguments.text());
    reply.SerializeToString(response.mutable_result());
    response.set_status(RpcResponse::OK);
    return response;
}

void on_message(const muduo::net::TcpConnectionPtr& connection, muduo::net::Buffer* input,
                muduo::Timestamp) {
    for (;;) {
        const auto frame = zenrpc::decode_frame({input->peek(), input->readableBytes()});
        if (frame.status == zenrpc::DecodeStatus::incomplete) {
            return;
        }
        if (frame.status == zenrpc::DecodeStatus::invalid ||
            frame.frame.type != zenrpc::MessageType::request) {
            connection->forceClose();
            return;
        }

        // Dispatch consumes the borrowed payload before the input buffer advances.
        const auto payload = dispatch(frame.frame.payload).SerializeAsString();
        const auto request_id = frame.frame.request_id;
        input->retrieve(frame.consumed);
        connection->send(
            zenrpc::encode_frame({zenrpc::MessageType::response, request_id, payload}));
    }
}

}  // namespace

int main(int argc, char** argv) {
    const auto port = argc == 2 ? zenrpc::demo::parse_port(argv[1]) : std::uint16_t{0};
    if (port == 0) {
        std::cerr << "Usage: zenrpc_server PORT\n";
        return 1;
    }

    muduo::net::EventLoop loop;
    muduo::net::TcpServer server(&loop, muduo::net::InetAddress(port, true), "ZenRPC");
    server.setMessageCallback(on_message);
    server.start();
    std::cout << "Listening on 127.0.0.1:" << port << std::endl;
    loop.loop();
}
