"""Run ZenRPC against a separate loopback server process."""

import select
import socket
import struct
import subprocess
import sys
import tempfile
from functools import partial

HEADER = struct.Struct("!4sBBHII")
MAX_PAYLOAD = 1024 * 1024
SERVICE = b"zenrpc.demo.EchoService"
FRAGMENTED_REPLY = "分段响应 ".encode("utf-8") * 1024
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
        check(chunk, "peer closed before all expected bytes arrived")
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

    result = subprocess.run([client, str(port), "first", "极光 RPC", ""],
                            capture_output=True, timeout=TIMEOUT)
    check(result.returncode == 0, result.stderr.decode("utf-8", errors="replace"))
    check(result.stdout == "first\n极光 RPC\n\n".encode(), "unexpected replies from sequential calls")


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


def payload_limit(port, _client):
    text = b"x" * MAX_PAYLOAD
    # The nested Protobuf length fields keep the same width after removing the envelope overhead.
    overhead = len(request(41, text)) - HEADER.size - len(text)
    text = text[:-overhead]
    wire = request(41, text)
    check(len(wire) == HEADER.size + MAX_PAYLOAD, "request must reach the frame payload limit")

    with connect(port) as connection:
        connection.sendall(wire)
        expect_response(connection, 41, text=text)
        connection.sendall(request(42, b"after large frame"))
        expect_response(connection, 42, text=b"after large frame")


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
        connection.sendall(frame(5, field(1, SERVICE)) + request(6, b"still connected") +
                           frame(7, field(2, b"Echo")))
        expect_response(connection, 5, INVALID_REQUEST)
        expect_response(connection, 6, text=b"still connected")
        expect_response(connection, 7, INVALID_REQUEST)


def invalid_frame(port, _client):
    with connect(port) as connection:
        connection.sendall(b"BAD!" + request(1, b"ignored")[4:])
        check(connection.recv(1) == b"", "server should close a connection with invalid framing")
    with connect(port) as connection:
        connection.sendall(request(2, b"server still accepting"))
        expect_response(connection, 2, text=b"server still accepting")


def expect_request(connection, request_id, text):
    expected = request(request_id, text)
    check(receive_exactly(connection, len(expected)) == expected,
          f"expected request {request_id} on this connection")


def response_frame(request_id, payload):
    return HEADER.pack(b"ZENR", 1, 2, 0, request_id, len(payload)) + payload


def reply(request_id, text):
    return response_frame(request_id, b"\x08\x01" + field(2, field(1, text)))


def client_unknown_method(port, client):
    for options in (["--method", "DoesNotExist", "--timeout-ms", "1000"],
                    ["--timeout-ms", "1000", "--method", "DoesNotExist"]):
        result = subprocess.run([client, *options, str(port), "first", "second"],
                                capture_output=True, timeout=TIMEOUT)
        check(result.returncode == 1, f"unexpected client exit: {result.returncode}")
        check(result.stdout == b"", f"unexpected client output: {result.stdout!r}")
        check(result.stderr == b"Echo RPC returned UNKNOWN_METHOD\n",
              f"unexpected client diagnostic: {result.stderr!r}")


def send_error_response(connection, payload):
    expect_request(connection, 2, b"second")
    connection.sendall(response_frame(2, payload))
    check(connection.recv(1) == b"", "client continued after a failed response")


def client_reuse(connection):
    expect_request(connection, 2, b"second")
    connection.sendall(reply(2, b"second"))
    expect_request(connection, 3, b"third")
    connection.sendall(reply(3, b"third"))
    check(connection.recv(1) == b"", "client did not close after its final response")


def client_fragmented_response(connection):
    expect_request(connection, 2, b"second")
    wire = reply(2, FRAGMENTED_REPLY)
    text_split = len(wire) - len(FRAGMENTED_REPLY) + 1
    connection.sendall(wire[:7])
    check(not select.select([connection], [], [], 0.05)[0],
          "client sent another request before receiving the complete header")
    connection.sendall(wire[7:text_split])
    check(not select.select([connection], [], [], 0.05)[0],
          "client sent another request before receiving the complete payload")
    connection.sendall(wire[text_split:])
    expect_request(connection, 3, b"third")
    connection.sendall(reply(3, b"third"))
    check(connection.recv(1) == b"", "client did not close after its final response")


def client_request_id(connection):
    expect_request(connection, 2, b"second")
    connection.sendall(reply(1, b"stale reply"))
    check(connection.recv(1) == b"", "client continued after a mismatched request ID")


def client_timeout(connection):
    expect_request(connection, 2, b"second")
    # Each fragment arrives within the per-call budget, but the response never completes.
    try:
        for byte in reply(2, b"second")[:HEADER.size]:
            connection.sendall(bytes([byte]))
            if select.select([connection], [], [], 0.05)[0]:
                check(connection.recv(1) == b"", "client sent another request after timing out")
                return
    except (ConnectionResetError, BrokenPipeError):
        # Closing with an unread fragment can reset the connection instead of returning EOF.
        return
    raise AssertionError("client kept waiting as response fragments arrived")


def client_disconnect(connection):
    expect_request(connection, 2, b"second")
    connection.sendall(reply(2, b"second")[:HEADER.size + 1])
    connection.shutdown(socket.SHUT_WR)
    check(connection.recv(1) == b"", "client continued after a truncated response and EOF")


def client_reset(connection):
    expect_request(connection, 2, b"second")
    connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    connection.close()


def run_client_case(client, case, expected_error, expected_output=None):
    if expected_output is None:
        expected_output = b"first\n" if expected_error else b"first\nsecond\nthird\n"
    with socket.socket() as listener:
        listener.settimeout(TIMEOUT)
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        port = listener.getsockname()[1]
        timeout_ms = "350" if case == client_timeout else "3000"
        args = [client, "--timeout-ms", timeout_ms, str(port), "first", "second", "third"]
        # A large reply can fill a pipe before the peer sees the client's next request.
        with tempfile.TemporaryFile() as output, subprocess.Popen(
            args, stdout=output, stderr=subprocess.PIPE
        ) as process:
            try:
                connection, _ = listener.accept()
                with connection:
                    connection.settimeout(TIMEOUT)
                    connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    expect_request(connection, 1, b"first")
                    connection.sendall(reply(1, b"first"))
                    case(connection)
                    _, stderr = process.communicate(timeout=TIMEOUT)
                output.seek(0)
                stdout = output.read()
                check(process.returncode == (1 if expected_error else 0),
                      f"exit {process.returncode}, stderr {stderr!r}")
                check(stdout == expected_output, f"unexpected client output: {stdout!r}")
                check(stderr == expected_error, f"unexpected client diagnostic: {stderr!r}")
            finally:
                if process.poll() is None:
                    process.kill()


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
        "payload_limit": payload_limit,
        "invalid_rpc": invalid_rpc,
        "invalid_frame": invalid_frame,
        "client_unknown_method": client_unknown_method,
    }
    client_cases = {
        "client_reuse": (client_reuse, b""),
        "client_fragmented_response": (client_fragmented_response, b"",
                                       b"first\n" + FRAGMENTED_REPLY + b"\nthird\n"),
        "client_request_id": (client_request_id, b"response request ID mismatch: expected 2, received 1\n"),
        "client_timeout": (client_timeout, b"RPC timed out\n"),
        "client_disconnect": (client_disconnect,
                              b"server disconnected before the complete response arrived\n"),
        "client_reset": (client_reset, b"server disconnected during RPC\n"),
        "client_invalid_request": (partial(send_error_response, payload=b"\x08\x03\x12\x01\x0a"),
                                   b"Echo RPC returned INVALID_REQUEST\n"),
        "client_unspecified_status": (partial(send_error_response, payload=b""),
                                       b"invalid RPC response status: STATUS_UNSPECIFIED\n"),
        "client_unknown_status": (partial(send_error_response, payload=b"\x08\x11"),
                                  b"unknown RPC response status: 17\n"),
        "client_invalid_response": (partial(send_error_response, payload=b"\x12\x02x"),
                                     b"invalid Protobuf response\n"),
        "client_invalid_result": (partial(send_error_response, payload=b"\x08\x01\x12\x01\x0a"),
                                   b"invalid Protobuf Echo result\n"),
    }
    if test in client_cases:
        run_client_case(client_path, *client_cases[test])
    else:
        run_case(cases[test], server_path, client_path)
