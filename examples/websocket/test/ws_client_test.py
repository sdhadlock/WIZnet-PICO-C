#!/usr/bin/env python3
"""
Test script for the WebSocket client example (wizchip_websocket_client).

The script is the WebSocket server. It waits for the board to connect and answers each
connection in a different way: a normal handshake, a wrong handshake, protocol errors,
Close from the server, TCP FIN / RST. Then it checks what the client sends back.
The client reconnects 3 s after every disconnection, so each connection takes about 3 s.

Requirements:
    Python 3.9 or later
    pip install pyserial                       # only for --serial

Usage:
    python ws_client_test.py                   # listen on port 8080, about 2 minutes
    python ws_client_test.py --serial COM9     # also check the client's serial log
    python ws_client_test.py --slow            # also run the test that takes about 15 s
    python ws_client_test.py --only C3 C5      # run selected tests
"""

import argparse
import base64
import hashlib
import socket
import struct
import threading
import time

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
MAX_PAYLOAD = 2040     # WS_PAYLOAD_MAX_SIZE of the example
RECONNECT_DELAY = 3.0  # WS_RECONNECT_DELAY_MS
SEND_INTERVAL = 1.0    # WS_SEND_INTERVAL_MS
SEND_COUNT = 10        # WS_SEND_COUNT
CLOSE_TIMEOUT = 1.0    # WS_CLOSE_TIMEOUT_MS
HANDSHAKE_TIMEOUT = 5.0  # WS_HANDSHAKE_TIMEOUT_MS

OP_CONT, OP_TEXT, OP_BINARY, OP_CLOSE, OP_PING, OP_PONG = 0x0, 0x1, 0x2, 0x8, 0x9, 0xA

KEYS = []         # Sec-WebSocket-Key of every connection
LOCAL_PORTS = []  # Source port of every connection


def accept_value(key):
    return base64.b64encode(hashlib.sha1(key.encode() + GUID).digest()).decode()


def close_payload(code):
    return struct.pack("!H", code)


class SerialLog:
    """Collect the client's USB serial output in a background thread."""

    def __init__(self, port):
        import serial

        self.ser = serial.Serial(port, 115200, timeout=0.1)
        self.lines = []
        self.lock = threading.Lock()
        self.running = True
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        buf = b""
        while self.running:
            try:
                data = self.ser.read(4096)
            except Exception:
                break
            if not data:
                continue
            buf += data
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                with self.lock:
                    self.lines.append((time.time(), line.decode("utf-8", "replace").rstrip()))

    def wait_for(self, text, since, timeout=3.0):
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                for t, line in self.lines:
                    if t >= since and text in line:
                        return line
            time.sleep(0.05)
        raise AssertionError(f"serial log: {text!r} not found")

    def close(self):
        self.running = False
        self.thread.join(1)
        self.ser.close()


class Conn:
    """One TCP connection from the board."""

    def __init__(self, sock, addr):
        self.sock = sock
        self.addr = addr
        self.sock.settimeout(5.0)
        self.buf = b""

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        self.sock.close()

    def reset(self):
        """Close with TCP RST instead of FIN."""
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("hh", 1, 0))
        self.sock.close()

    def send_raw(self, data):
        self.sock.sendall(data)

    def _fill(self):
        data = self.sock.recv(65536)
        if not data:
            raise ConnectionError("connection closed by client")
        self.buf += data

    def recv_until(self, marker):
        while marker not in self.buf:
            self._fill()
        idx = self.buf.index(marker) + len(marker)
        out, self.buf = self.buf[:idx], self.buf[idx:]
        return out

    def recv_exact(self, n):
        while len(self.buf) < n:
            self._fill()
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def read_request(self):
        head = self.recv_until(b"\r\n\r\n").decode()
        request_line, *header_lines = head.split("\r\n")
        headers = {}
        for line in header_lines:
            if ":" in line:
                name, value = line.split(":", 1)
                headers[name.strip().lower()] = value.strip()
        key = headers.get("sec-websocket-key", "")
        KEYS.append(key)
        LOCAL_PORTS.append(self.addr[1])
        return request_line, headers, key

    @staticmethod
    def response(key, upgrade="websocket", connection="Upgrade", accept=None, extra=()):
        lines = ["HTTP/1.1 101 Switching Protocols"]
        if upgrade is not None:
            lines.append(f"Upgrade: {upgrade}")
        if connection is not None:
            lines.append(f"Connection: {connection}")
        lines.append(f"Sec-WebSocket-Accept: {accept or accept_value(key)}")
        lines.extend(extra)
        return ("\r\n".join(lines) + "\r\n\r\n").encode()

    def handshake(self):
        _, _, key = self.read_request()
        self.send_raw(self.response(key))
        return key

    @staticmethod
    def frame(opcode, payload=b"", fin=True, mask=False, rsv=0):
        """Server frame. Unmasked unless mask=True (a protocol error for a server)."""
        b0 = (0x80 if fin else 0) | (rsv << 4) | opcode
        mask_bit = 0x80 if mask else 0
        n = len(payload)
        if n <= 125:
            header = struct.pack("!BB", b0, mask_bit | n)
        elif n <= 0xFFFF:
            header = struct.pack("!BBH", b0, mask_bit | 126, n)
        else:
            header = struct.pack("!BBQ", b0, mask_bit | 127, n)
        if not mask:
            return header + payload
        key = b"\x11\x22\x33\x44"
        return header + key + bytes(b ^ key[i & 3] for i, b in enumerate(payload))

    def send_frame(self, opcode, payload=b"", **kw):
        self.send_raw(self.frame(opcode, payload, **kw))

    def recv_frame(self):
        """Return (fin, opcode, payload, masking key). Client frames must be masked."""
        b0, b1 = self.recv_exact(2)
        if not b1 & 0x80:
            raise AssertionError("client frame is not masked")
        n = b1 & 0x7F
        if n == 126:
            n = struct.unpack("!H", self.recv_exact(2))[0]
        elif n == 127:
            n = struct.unpack("!Q", self.recv_exact(8))[0]
        mask = self.recv_exact(4)
        payload = bytes(b ^ mask[i & 3] for i, b in enumerate(self.recv_exact(n)))
        return bool(b0 & 0x80), b0 & 0x0F, payload, mask

    def next_frame(self):
        """Next frame other than the client's periodic text messages."""
        while True:
            frame = self.recv_frame()
            if frame[1] != OP_TEXT:
                return frame

    def expect_pong(self, payload):
        fin, opcode, got, _ = self.next_frame()
        if (fin, opcode, got) != (True, OP_PONG, payload):
            raise AssertionError(f"expected Pong {payload!r}, got opcode 0x{opcode:x} {got!r}")

    def expect_close(self, code):
        fin, opcode, payload, _ = self.next_frame()
        if opcode != OP_CLOSE:
            raise AssertionError(f"expected Close, got opcode 0x{opcode:x}")
        got = struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else None
        if got != code:
            raise AssertionError(f"expected Close {code}, got {got}")

    def wait_closed(self, timeout):
        """Discard data until the client closes. Return ('FIN' or 'RST', seconds, bytes discarded)."""
        start = time.time()
        discarded = len(self.buf)
        self.buf = b""
        self.sock.settimeout(timeout)
        try:
            while True:
                data = self.sock.recv(65536)
                if not data:
                    return "FIN", time.time() - start, discarded
                discarded += len(data)
        except ConnectionResetError:
            return "RST", time.time() - start, discarded
        except socket.timeout:
            raise AssertionError(f"client did not close the connection within {timeout} s")

    def expect_fin(self, timeout=2.0, no_data=False):
        kind, elapsed, discarded = self.wait_closed(timeout)
        if kind != "FIN":
            raise AssertionError(f"expected FIN from client, got {kind}")
        if no_data and discarded:
            raise AssertionError(f"client sent {discarded} bytes before FIN")
        return elapsed

    def close_normally(self):
        """Close handshake started by the server, then the server closes TCP first."""
        self.send_frame(OP_CLOSE, close_payload(1000))
        self.expect_close(1000)
        self.close()


class Server:
    def __init__(self, port):
        self.port = port
        self.sock = None
        self.closed_at = None  # Time the last connection was closed by the test
        self.listen()

    def listen(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("0.0.0.0", self.port))
        self.sock.listen(4)

    def stop_listening(self):
        self.sock.close()
        self.sock = None

    def accept(self, timeout=10.0):
        self.sock.settimeout(timeout)
        try:
            sock, addr = self.sock.accept()
        except socket.timeout:
            raise AssertionError(f"no connection from the client within {timeout} s")
        return Conn(sock, addr)

    def flush(self):
        """Drop connections waiting in the backlog."""
        self.sock.settimeout(0.1)
        while True:
            try:
                sock, _ = self.sock.accept()
                sock.close()
            except OSError:
                return


def expect_log(args, text, since, timeout=3.0):
    if args.log:
        args.log.wait_for(text, since, timeout)


def expect_reconnect(srv, closed_at):
    """The next connection arrives about WS_RECONNECT_DELAY_MS after the previous one is closed."""
    c = srv.accept(timeout=RECONNECT_DELAY + 5)
    delay = time.time() - closed_at
    if not RECONNECT_DELAY - 0.5 <= delay <= RECONNECT_DELAY + 1.5:
        c.close()
        raise AssertionError(f"reconnected after {delay:.1f} s, expected about {RECONNECT_DELAY:.0f} s")
    print(f"      reconnected after {delay:.1f} s")
    return c


# ----------------------------------------------------------------------------------------------------
# Tests
# ----------------------------------------------------------------------------------------------------
def c1_request(srv, args):
    with srv.accept() as c:
        request_line, headers, key = c.read_request()
        host = "%s:%d" % c.sock.getsockname()[:2]
        problems = []
        if request_line != "GET / HTTP/1.1":
            problems.append(f"request line {request_line!r}")
        if headers.get("host") != host:
            problems.append(f"Host {headers.get('host')!r} != {host!r}")
        if headers.get("upgrade", "").lower() != "websocket":
            problems.append(f"Upgrade {headers.get('upgrade')!r}")
        if "upgrade" not in [t.strip().lower() for t in headers.get("connection", "").split(",")]:
            problems.append(f"Connection {headers.get('connection')!r}")
        if headers.get("sec-websocket-version") != "13":
            problems.append(f"Sec-WebSocket-Version {headers.get('sec-websocket-version')!r}")
        try:
            if len(base64.b64decode(key, validate=True)) != 16:
                problems.append(f"Sec-WebSocket-Key {key!r} is not 16 bytes")
        except ValueError:
            problems.append(f"Sec-WebSocket-Key {key!r} is not Base64")
        for name in ("sec-websocket-extensions", "sec-websocket-protocol"):
            if name in headers:
                problems.append(f"unexpected {name}")
        if problems:
            raise AssertionError(", ".join(problems))
        c.send_raw(c.response(key))
        fin, opcode, payload, _ = c.recv_frame()
        if (fin, opcode, payload) != (True, OP_TEXT, b"Hello, WIZnet! #1"):
            raise AssertionError(f"first frame {(fin, opcode, payload)!r}")
        c.close_normally()


def c2_messages(srv, args):
    with srv.accept() as c:
        c.handshake()
        since = time.time()
        times, masks = [], []
        for n in range(1, 4):
            fin, opcode, payload, mask = c.recv_frame()
            expected = f"Hello, WIZnet! #{n}".encode()
            if (fin, opcode, payload) != (True, OP_TEXT, expected):
                raise AssertionError(f"message {n}: {(fin, opcode, payload)!r}")
            times.append(time.time())
            masks.append(mask)
            c.send_frame(OP_TEXT, payload)
            expect_log(args, f"Recv Text {len(expected)} bytes : {expected.decode()}", since)
        intervals = [b - a for a, b in zip(times, times[1:])]
        print(f"      intervals {', '.join(f'{d:.2f}' for d in intervals)} s, masking keys {', '.join(m.hex() for m in masks)}")
        if not all(SEND_INTERVAL - 0.2 <= d <= SEND_INTERVAL + 0.3 for d in intervals):
            raise AssertionError(f"interval {intervals}")
        if len(set(masks)) != len(masks):
            raise AssertionError("masking key reused")
        c.send_frame(OP_BINARY, bytes(range(256)) * 2)
        expect_log(args, "Recv Binary 512 bytes", since)
        c.close_normally()


def c3_ping(srv, args):
    with srv.accept() as c:
        c.handshake()
        since = time.time()
        for payload in (b"", b"abc", bytes(range(125))):
            c.send_frame(OP_PING, payload)
            c.expect_pong(payload)
        expect_log(args, "Ping 125 bytes -> Pong", since)
        c.send_frame(OP_PONG, b"unsolicited")
        c.send_frame(OP_PING, b"x")
        c.expect_pong(b"x")
        c.close_normally()


def c4_server_close(srv, args):
    cases = [
        ("Close 1000", close_payload(1000), 1000),
        ("Close 3000 + reason", close_payload(3000) + b"bye", 3000),
        ("Close without code", b"", None),
        ("Close 999 (invalid)", close_payload(999), 1002),
        ("Close 1005 (reserved)", close_payload(1005), 1002),
        ("Close with 1-byte payload", b"\x03", 1002),
    ]
    for i, (name, payload, expected) in enumerate(cases):
        with srv.accept() as c:
            c.handshake()
            c.send_frame(OP_CLOSE, payload)
            c.expect_close(expected)
            if i == 0:
                # The server closes TCP first, the client must answer with FIN
                c.sock.shutdown(socket.SHUT_WR)
                elapsed = c.expect_fin(timeout=1.0)
                print(f"      {name} -> Close {expected}, client FIN {elapsed * 1000:.0f} ms after server FIN")
            else:
                print(f"      {name} -> Close {expected}")


def c5_close_timeout(srv, args):
    with srv.accept() as c:
        c.handshake()
        since = time.time()
        c.send_frame(OP_CLOSE, close_payload(1000))
        c.expect_close(1000)
        elapsed = c.expect_fin(timeout=3.0)
        print(f"      server kept TCP open, client FIN after {elapsed:.2f} s")
        if not CLOSE_TIMEOUT - 0.2 <= elapsed <= CLOSE_TIMEOUT + 0.5:
            raise AssertionError(f"FIN after {elapsed:.2f} s, expected about {CLOSE_TIMEOUT} s")
        expect_log(args, "Close timeout", since)


def c6_client_close(srv, args):
    with srv.accept() as c:
        c.handshake()
        since = time.time()
        for n in range(1, SEND_COUNT + 1):
            fin, opcode, payload, _ = c.recv_frame()
            if payload != f"Hello, WIZnet! #{n}".encode():
                raise AssertionError(f"message {n}: {payload!r}")
            c.send_frame(OP_TEXT, payload)
        last = time.time()
        fin, opcode, payload, _ = c.recv_frame()
        if opcode != OP_CLOSE or payload != close_payload(1000):
            raise AssertionError(f"expected Close 1000, got opcode 0x{opcode:x} {payload!r}")
        print(f"      Close 1000 from client {time.time() - last:.2f} s after message #{SEND_COUNT}")
        c.send_frame(OP_CLOSE, close_payload(1000))
        c.sock.shutdown(socket.SHUT_WR)
        c.expect_fin(timeout=1.0)
        expect_log(args, f"{SEND_COUNT} messages sent -> Close 1000", since)
        expect_log(args, "Close 1000 received", since)


def c7_bad_status(srv, args):
    with srv.accept() as c:
        since = time.time()
        c.read_request()
        c.send_raw(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n")
        c.expect_fin(no_data=True)
        expect_log(args, "Handshake failed : HTTP status 404", since)
    with expect_reconnect(srv, time.time()) as c:
        c.handshake()
        c.close_normally()


def c8_bad_accept(srv, args):
    with srv.accept() as c:
        since = time.time()
        _, _, key = c.read_request()
        c.send_raw(c.response(key, accept=accept_value(key + "x")[:28]))
        c.expect_fin(no_data=True)
        expect_log(args, "Sec-WebSocket-Accept mismatch", since)


def c9_bad_headers(srv, args):
    cases = [
        ("no Upgrade", dict(upgrade=None)),
        ("Connection: close", dict(connection="close")),
        ("extension not requested", dict(extra=["Sec-WebSocket-Extensions: permessage-deflate"])),
        ("subprotocol not requested", dict(extra=["Sec-WebSocket-Protocol: chat"])),
    ]
    for name, kw in cases:
        with srv.accept() as c:
            since = time.time()
            _, _, key = c.read_request()
            c.send_raw(c.response(key, **kw))
            c.expect_fin(no_data=True)
            expect_log(args, "Handshake failed : invalid", since)
            print(f"      {name} : closed without frames")


def c10_handshake_timeout(srv, args):
    with srv.accept() as c:
        since = time.time()
        c.read_request()
        elapsed = c.expect_fin(timeout=HANDSHAKE_TIMEOUT + 3)
        print(f"      no response, client FIN after {elapsed:.2f} s")
        if not HANDSHAKE_TIMEOUT - 0.3 <= elapsed <= HANDSHAKE_TIMEOUT + 0.5:
            raise AssertionError(f"FIN after {elapsed:.2f} s, expected about {HANDSHAKE_TIMEOUT} s")
        expect_log(args, "Handshake timeout", since)


def c11_split_response(srv, args):
    with srv.accept() as c:
        _, _, key = c.read_request()
        for b in c.response(key):
            c.send_raw(bytes([b]))
            time.sleep(0.01)
        fin, opcode, payload, _ = c.recv_frame()
        if payload != b"Hello, WIZnet! #1":
            raise AssertionError(f"first frame {payload!r}")
        c.close_normally()


def c12_frame_with_response(srv, args):
    with srv.accept() as c:
        _, _, key = c.read_request()
        c.send_raw(c.response(key) + c.frame(OP_PING, b"first"))
        c.expect_pong(b"first")
        c.close_normally()


def c13_masked_frame(srv, args):
    with srv.accept() as c:
        since = time.time()
        c.handshake()
        c.send_frame(OP_TEXT, b"masked", mask=True)
        c.expect_close(1002)
        c.expect_fin()
        expect_log(args, "Protocol error -> Close 1002", since)


def c14_rsv_opcode(srv, args):
    for name, frame in (("RSV1 set", Conn.frame(OP_TEXT, b"a", rsv=4)), ("opcode 0x3", Conn.frame(0x3, b"a")),
                        ("fragmented Ping", Conn.frame(OP_PING, b"a", fin=False))):
        with srv.accept() as c:
            c.handshake()
            c.send_raw(frame)
            c.expect_close(1002)
            c.expect_fin()
            print(f"      {name} -> Close 1002")


def c15_too_big(srv, args):
    with srv.accept() as c:
        since = time.time()
        c.handshake()
        c.send_frame(OP_TEXT, b"x" * (MAX_PAYLOAD + 1))
        c.expect_close(1009)
        c.expect_fin()
        expect_log(args, "Message too big -> Close 1009", since)


def c16_large_frames(srv, args):
    with srv.accept() as c:
        c.handshake()
        since = time.time()
        for opcode, n in ((OP_TEXT, 125), (OP_TEXT, 126), (OP_TEXT, MAX_PAYLOAD), (OP_BINARY, MAX_PAYLOAD)):
            c.send_frame(opcode, b"y" * n)
        c.send_frame(OP_PING, b"after")
        c.expect_pong(b"after")
        expect_log(args, f"Recv Text {MAX_PAYLOAD} bytes", since)
        expect_log(args, f"Recv Binary {MAX_PAYLOAD} bytes", since)
        c.close_normally()


def c17_fragments(srv, args):
    with srv.accept() as c:
        c.handshake()
        since = time.time()
        c.send_frame(OP_TEXT, b"Hel", fin=False)
        c.send_frame(OP_PING, b"in between")
        c.expect_pong(b"in between")
        c.send_frame(OP_CONT, b"lo, ", fin=False)
        c.send_frame(OP_CONT, b"WIZnet", fin=True)
        c.send_frame(OP_PING, b"after")
        c.expect_pong(b"after")
        expect_log(args, "Recv Text (FIN=0) 3 bytes : Hel", since)
        expect_log(args, "Recv Continuation 6 bytes", since)
        c.close_normally()
    for name, frames in (("continuation without start", [Conn.frame(OP_CONT, b"a")]),
                         ("new message inside a fragmented one",
                          [Conn.frame(OP_TEXT, b"a", fin=False), Conn.frame(OP_TEXT, b"b")])):
        with srv.accept() as c:
            c.handshake()
            c.send_raw(b"".join(frames))
            c.expect_close(1002)
            c.expect_fin()
            print(f"      {name} -> Close 1002")


def c18_server_fin(srv, args):
    with srv.accept() as c:
        since = time.time()
        c.handshake()
        c.recv_frame()
        c.sock.shutdown(socket.SHUT_WR)
        elapsed = c.expect_fin(timeout=1.0)
        closed_at = time.time()
        print(f"      server FIN without Close frame, client FIN after {elapsed * 1000:.0f} ms")
        expect_log(args, "Closed by server", since)
    with expect_reconnect(srv, closed_at) as c:
        c.handshake()
        c.close_normally()


def c19_server_rst(srv, args):
    with srv.accept() as c:
        since = time.time()
        c.handshake()
        c.recv_frame()
        c.reset()
        closed_at = time.time()
        expect_log(args, "Connection reset", since)
    with expect_reconnect(srv, closed_at) as c:
        c.handshake()
        c.close_normally()


def c20_refused(srv, args):
    with srv.accept() as c:
        c.handshake()
        c.close_normally()
    srv.stop_listening()
    since = time.time()
    time.sleep(RECONNECT_DELAY * 2)
    srv.listen()
    listen_at = time.time()
    expect_log(args, "Connect failed", since, timeout=0.5)
    with srv.accept(timeout=RECONNECT_DELAY + 3) as c:
        delay = time.time() - listen_at
        print(f"      connection refused while not listening, next connection {delay:.1f} s after listen")
        if delay > RECONNECT_DELAY + 1.0:
            raise AssertionError(f"next connection after {delay:.1f} s")
        c.handshake()
        c.close_normally()


def c21_unique(srv, args):
    keys = [k for k in KEYS if k]
    if len(keys) < 5:
        raise AssertionError(f"only {len(keys)} keys collected, run the other tests first")
    if len(set(keys)) != len(keys):
        raise AssertionError("Sec-WebSocket-Key reused")
    if len(set(LOCAL_PORTS)) != len(LOCAL_PORTS):
        raise AssertionError(f"local port reused : {sorted(LOCAL_PORTS)}")
    print(f"      {len(keys)} connections : all keys and local ports are different "
          f"(ports {min(LOCAL_PORTS)} ~ {max(LOCAL_PORTS)})")


TESTS = [
    ("C1", "Handshake request", c1_request, False),
    ("C2", "Text messages every 1 s, masked, echo received", c2_messages, False),
    ("C3", "Ping -> Pong", c3_ping, False),
    ("C4", "Close from server and status codes", c4_server_close, False),
    ("C5", "Server keeps TCP open after Close -> client FIN after 1 s", c5_close_timeout, False),
    ("C6", "Client Close 1000 after 10 messages", c6_client_close, True),
    ("C7", "HTTP 404 -> TCP close, reconnect after 3 s", c7_bad_status, False),
    ("C8", "Wrong Sec-WebSocket-Accept -> TCP close", c8_bad_accept, False),
    ("C9", "Invalid response headers -> TCP close", c9_bad_headers, False),
    ("C10", "Handshake timeout (5 s)", c10_handshake_timeout, False),
    ("C11", "Response sent byte by byte", c11_split_response, False),
    ("C12", "Frame in the same segment as the response", c12_frame_with_response, False),
    ("C13", "Masked frame from server -> Close 1002", c13_masked_frame, False),
    ("C14", "RSV bit / unknown opcode / fragmented Ping -> Close 1002", c14_rsv_opcode, False),
    ("C15", "Too big message -> Close 1009", c15_too_big, False),
    ("C16", "Messages of 125 ~ 2040 bytes", c16_large_frames, False),
    ("C17", "Fragmented message, bad fragment order -> Close 1002", c17_fragments, False),
    ("C18", "Server FIN without Close -> client FIN, reconnect", c18_server_fin, False),
    ("C19", "Server RST -> reconnect", c19_server_rst, False),
    ("C20", "Server not listening -> retry every 3 s", c20_refused, False),
    ("C21", "Random key and local port for every connection", c21_unique, False),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--serial", help="serial port of the board, e.g. COM9, to check the client's log")
    parser.add_argument("--slow", action="store_true", help="run the slow test too")
    parser.add_argument("--only", nargs="*", help="test IDs to run, e.g. C3 C10")
    args = parser.parse_args()

    args.log = SerialLog(args.serial) if args.serial else None
    srv = Server(args.port)
    print(f"Listening on port {args.port}, waiting for the board" + (f", serial log {args.serial}" if args.serial else ""))

    passed = failed = skipped = 0
    try:
        for tid, name, func, slow in TESTS:
            if args.only and tid not in args.only:
                continue
            if slow and not args.slow and not args.only:
                print(f"SKIP {tid:4} {name} (use --slow)")
                skipped += 1
                continue
            start = time.time()
            try:
                func(srv, args)
                print(f"PASS {tid:4} {name} ({time.time() - start:.1f} s)")
                passed += 1
            except Exception as e:
                print(f"FAIL {tid:4} {name} : {type(e).__name__}: {e}")
                failed += 1
                # Let the client time out and drop any connection made in the meantime
                time.sleep(HANDSHAKE_TIMEOUT + 1)
                srv.flush()
    finally:
        if args.log:
            args.log.close()

    print(f"\n{passed} passed, {failed} failed, {skipped} skipped")
    return failed


if __name__ == "__main__":
    raise SystemExit(main())
