# ZenRPC

ZenRPC is a C++17 project for learning how an RPC transport is built. The Echo demo sends a Protobuf request over TCP to a Muduo server running on IPv4 loopback.

## Build and test

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The frame codec and its tests require only a C++17 compiler and CMake 3.20 or later.

On Linux or WSL, enable the Echo demo with Muduo, Boost headers and Protobuf installed. The build needs both `protoc` and the Protobuf C++ library. The TCP tests also need Python 3.7 or later. Set `CMAKE_PREFIX_PATH` if Muduo was installed outside the usual search paths. For a Muduo source tree and build directory, pass `MUDUO_INCLUDE_DIR`, `MUDUO_NET_LIBRARY`, and `MUDUO_BASE_LIBRARY` to CMake with `-D`.

```bash
cmake -S . -B build-rpc -DZENRPC_BUILD_RPC=ON
cmake --build build-rpc
ctest --test-dir build-rpc --output-on-failure
```

Run the server in one terminal and the client in another.

```bash
./build-rpc/zenrpc_server 9000
```

```bash
./build-rpc/zenrpc_client 9000 "hello ZenRPC"
# hello ZenRPC

./build-rpc/zenrpc_client --timeout-ms 1000 9000 "first call" "second call"
# first call
# second call
```

The client opens one connection for all supplied texts and prints one reply per call. It sends the next request after receiving the previous reply and checks that every reply carries the corresponding request ID. The default timeout is 3000 ms. The connection attempt has its own timeout, and each call uses a single deadline for sending the request and receiving the complete response. A timeout, disconnect, or unexpected request ID ends the client with a nonzero exit code.

Run the client integration tests to reproduce sequential calls, mismatched IDs, timeouts, disconnects, and RPC response errors on loopback.

```bash
ctest --test-dir build-rpc -R '^tcp\.client_' --output-on-failure
```

Run the stream and payload boundary tests together to verify fragmented requests and responses, multiple frames on one connection, and a request with exactly 1 MiB of Protobuf payload followed by another call on the same connection.

```bash
ctest --test-dir build-rpc -R '^tcp\.(fragmented|consecutive|payload_limit|client_fragmented_response)$' --output-on-failure
```

The demo dispatches `zenrpc.demo.EchoService/Echo`. The request payload is a Protobuf envelope containing the service name, method name and serialized arguments. The response echoes the request ID and contains an RPC status and serialized result. Unknown services or methods return `UNKNOWN_METHOD`. Malformed requests return `INVALID_REQUEST`. The server can handle later requests on the same connection after either error. Invalid frame headers close the connection.

With the demo server running, use `--method` to reproduce a server error. The default method is `Echo`.

```bash
./build-rpc/zenrpc_client --method DoesNotExist 9000 "hello ZenRPC"
# Echo RPC returned UNKNOWN_METHOD
echo $?
# 1
```

The client reports RPC errors, invalid response statuses, and Protobuf decoding errors on standard error. It exits with status `1` on the first failed call and keeps earlier successful replies on standard output. A successful response can carry an empty Echo result.

## Wire format

A frame contains a 16-byte header followed by its payload. Multi-byte integers use network byte order (big-endian).

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 4 | Magic bytes `ZENR` |
| 4 | 1 | Protocol version `1` |
| 5 | 1 | Message type, `1` for request and `2` for response |
| 6 | 2 | Reserved, must be zero |
| 8 | 4 | Request ID |
| 12 | 4 | Payload length in bytes, at most 1 MiB |

The decoder reads one frame at a time. A complete result gives the number of bytes consumed and a payload view that borrows the input buffer. The caller retains incomplete bytes and can call the decoder again on the remaining input after a complete frame.

[MPRPC](https://github.com/EricPengShuai/MPRPC) is a design reference for the RPC call flow. ZenRPC implements its frame format and codec independently.
