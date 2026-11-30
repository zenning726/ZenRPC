# ZenRPC

ZenRPC is a C++17 project for learning how an RPC transport is built. The current implementation provides binary request and response framing and tests for partial and consecutive frames.

## Build and test

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The frame codec and tests require only a C++17 compiler and CMake 3.20 or later.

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
