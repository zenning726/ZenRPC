"""Run ZenRPC against a separate loopback server process."""

import select
import socket
import struct
import subprocess
import sys
import tempfile

HEADER = struct.Struct("!4sBBHII")
SERVICE = b"zenrpc.demo.EchoService"
OK = 1
UNKNOWN_METHOD = 2
INVALID_REQUEST = 3
TIMEOUT = 3


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def varint(value):
    output = bytearray()
    while value >= 128:
        output.append((value & 127) | 128)
        value >>= 7
    output.append(value)
    return bytes(output)


def field(number, value):
    return bytes([(number << 3) | 2]) + varint(len(value)) + value


def frame(request_id, payload):
    return HEADER.pack(b"ZENR", 1, 1, 0, request_id, len(payload)) + payload


def request(request_id, text, service=SERVICE, method=b"Echo"):
    return frame(request_id, field(1, service) + field(2, method) + field(3, field(1, text)))


def receive_exactly(connection, count):
    data = bytearray()
    while len(data) < count:
        chunk = connection.recv(count - len(data))
        check(chunk, "server closed before the full response arrived")
        data.extend(chunk)
    return bytes(data)


def expect_response(connection, request_id, status=OK, text=b""):
    magic, version, kind, reserved, response_id, length = HEADER.unpack(
        receive_exactly(connection, HEADER.size)
    )
    check((magic, version, kind, reserved) == (b"ZENR", 1, 2, 0), "unexpected response header")
    check(response_id == request_id, f"wanted request ID {request_id}, received {response_id}")
    expected = b"\x08" + bytes([status])
    if status == OK and text:
        expected += field(2, field(1, text))
    check(length == len(expected), f"expected {len(expected)} response bytes, received {length}")
    check(receive_exactly(connection, length) == expected, "unexpected Protobuf response")


def connect(port):
    connection = socket.create_connection(("127.0.0.1", port), timeout=TIMEOUT)
    connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    return connection


def echo(port, client):
    for value in ("hello TCP", "极光 RPC", ""):
        result = subprocess.run([client, str(port), value], capture_output=True, timeout=TIMEOUT)
        check(result.returncode == 0, result.stderr.decode("utf-8", errors="replace"))
        check(result.stdout == value.encode("utf-8") + b"\n", "client did not echo the input")


def fragmented(port, _client):
    text = b"fragmented " * 4096
    wire = request(11, text)
    with connect(port) as connection:
        connection.sendall(wire[:7])
        check(not select.select([connection], [], [], 0.1)[0],
              "server responded to a partial header")
        body_split = HEADER.size + 5
        connection.sendall(wire[7:body_split])
        check(not select.select([connection], [], [], 0.1)[0],
              "server responded to a partial payload")
        connection.sendall(wire[body_split:])
        expect_response(connection, 11, text=text)


def consecutive(port, _client):
    with connect(port) as connection:
        connection.sendall(request(29, b"first") + request(30, b"second") + request(12, b"third"))
        expect_response(connection, 29, text=b"first")
        expect_response(connection, 30, text=b"second")
        expect_response(connection, 12, text=b"third")


def invalid_rpc(port, _client):
    with connect(port) as connection:
        connection.sendall(request(1, b"ignored", method=b"DoesNotExist"))
        expect_response(connection, 1, UNKNOWN_METHOD)
        connection.sendall(request(2, b"ignored", service=b"other.Service"))
        expect_response(connection, 2, UNKNOWN_METHOD)
        connection.sendall(frame(3, b"\x0a\x02x"))
        expect_response(connection, 3, INVALID_REQUEST)
        connection.sendall(frame(4, field(1, SERVICE) + field(2, b"Echo") + field(3, b"\x0a\x02x")))
        expect_response(connection, 4, INVALID_REQUEST)
        connection.sendall(request(5, b"still connected"))
        expect_response(connection, 5, text=b"still connected")


def invalid_frame(port, _client):
    with connect(port) as connection:
        connection.sendall(b"BAD!" + request(1, b"ignored")[4:])
        check(connection.recv(1) == b"", "server should close a connection with invalid framing")
    with connect(port) as connection:
        connection.sendall(request(2, b"server still accepting"))
        expect_response(connection, 2, text=b"server still accepting")


def run_case(case, server, client):
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]

    with tempfile.TemporaryFile() as errors, subprocess.Popen(
        [server, str(port)], stdout=subprocess.PIPE, stderr=errors
    ) as process:
        try:
            check(select.select([process.stdout], [], [], TIMEOUT)[0], "server startup timed out")
            ready = process.stdout.readline()
            check(ready == f"Listening on 127.0.0.1:{port}\n".encode(), f"server output: {ready!r}")
            case(port, client)
        except Exception:
            errors.seek(0)
            print(errors.read().decode("utf-8", errors="replace"), file=sys.stderr)
            raise
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=TIMEOUT)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    test, server_path, client_path = sys.argv[1:]
    cases = {
        "echo": echo,
        "fragmented": fragmented,
        "consecutive": consecutive,
        "invalid_rpc": invalid_rpc,
        "invalid_frame": invalid_frame,
    }
    run_case(cases[test], server_path, client_path)
