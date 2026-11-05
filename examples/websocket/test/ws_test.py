#!/usr/bin/env python3
"""
Test script for the WebSocket echo server example (wizchip_websocket_server).

Requirements:
    Python 3.9 or later
    pip install websockets

Usage:
    python ws_test.py                          # board at 192.168.11.2:80
    python ws_test.py --host 192.168.11.2      # set the board address
    python ws_test.py --slow                   # also run the timeout tests (about 40 s more)
    python ws_test.py --only T3 T10            # run selected tests

Normal cases use the websockets library, which also verifies Sec-WebSocket-Accept.
Protocol violations are sent with a plain socket (RawClient) because the library never sends them.
"""

import argparse
import asyncio
import base64
import hashlib
import os
import random
import socket
import string
import struct
import threading
import time

from websockets.asyncio.client import connect
from websockets.exceptions import ConnectionClosed

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
MAX_PAYLOAD = 2040  # WS_PAYLOAD_MAX_SIZE of the example

OP_CONT, OP_TEXT, OP_BINARY, OP_CLOSE, OP_PING, OP_PONG = 0x0, 0x1, 0x2, 0x8, 0x9, 0xA


class RawClient:
    """Minimal WebSocket client on a plain socket."""

    def __init__(self, host, port, timeout=5.0, rcvbuf=None):
        self.host = host
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        if rcvbuf:
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
        self.sock.settimeout(timeout)
        try:
            self.sock.connect((host, port))
        except OSError:
            self.sock.close()
            raise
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
            raise ConnectionError("connection closed by server")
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

    def build_request(self, version="13", key=None, path="/", omit_key=False):
        key = key or base64.b64encode(os.urandom(16)).decode()
        lines = [f"GET {path} HTTP/1.1", f"Host: {self.host}", "Upgrade: websocket", "Connection: Upgrade"]
        if not omit_key:
            lines.append(f"Sec-WebSocket-Key: {key}")
        lines.append(f"Sec-WebSocket-Version: {version}")
        return ("\r\n".join(lines) + "\r\n\r\n").encode(), key

    def read_http_response(self):
        head = self.recv_until(b"\r\n\r\n").decode()
        status_line, *header_lines = head.split("\r\n")
        headers = {}
        for line in header_lines:
            if ":" in line:
                name, value = line.split(":", 1)
                headers[name.strip().lower()] = value.strip()
        body = self.recv_exact(int(headers["content-length"])) if "content-length" in headers else b""
        return int(status_line.split()[1]), headers, body

    def check_accept(self, key, headers):
        expected = base64.b64encode(hashlib.sha1(key.encode() + GUID).digest()).decode()
        if headers.get("sec-websocket-accept") != expected:
            raise AssertionError(f"bad Sec-WebSocket-Accept {headers.get('sec-websocket-accept')} != {expected}")

    def handshake(self):
        request, key = self.build_request()
        self.send_raw(request)
        status, headers, _ = self.read_http_response()
        if status != 101:
            raise AssertionError(f"expected 101, got {status}")
        self.check_accept(key, headers)

    @staticmethod
    def frame(opcode, payload=b"", fin=True, mask=True, rsv=0):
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
        key = os.urandom(4)
        return header + key + bytes(b ^ key[i & 3] for i, b in enumerate(payload))

    def send_frame(self, opcode, payload=b"", **kw):
        self.send_raw(self.frame(opcode, payload, **kw))

    def recv_frame(self):
        b0, b1 = self.recv_exact(2)
        if b1 & 0x80:
            raise AssertionError("server frame must not be masked")
        n = b1 & 0x7F
        if n == 126:
            n = struct.unpack("!H", self.recv_exact(2))[0]
        elif n == 127:
            n = struct.unpack("!Q", self.recv_exact(8))[0]
        return bool(b0 & 0x80), b0 & 0x0F, self.recv_exact(n)

    def expect_frame(self, fin, opcode, payload):
        got = self.recv_frame()
        if got != (fin, opcode, payload):
            raise AssertionError(f"expected {(fin, opcode, payload)!r}, got {got!r}")

    def expect_close(self, code):
        fin, opcode, payload = self.recv_frame()
        if opcode != OP_CLOSE:
            raise AssertionError(f"expected Close, got opcode 0x{opcode:x}")
        got = struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else None
        if got != code:
            raise AssertionError(f"expected Close {code}, got {got}")

    def wait_server_close(self, timeout):
        """Return seconds until the server closes TCP, or None if it stays open."""
        start = time.time()
        self.sock.settimeout(timeout)
        try:
            while True:
                if not self.sock.recv(65536):
                    return time.time() - start
        except socket.timeout:
            return None
        except (ConnectionResetError, ConnectionAbortedError):
            return time.time() - start


def random_text(n):
    return "".join(random.choice(string.ascii_letters + string.digits) for _ in range(n))


def uri(args):
    return f"ws://{args.host}:{args.port}/"


async def ws_connect(args, **kw):
    """Connect with a few retries, a socket may still be re-opening on the board."""
    for attempt in range(10):
        try:
            return await connect(uri(args), ping_interval=None, open_timeout=5, **kw)
        except OSError:
            if attempt == 9:
                raise
            await asyncio.sleep(0.2)


def raw_connect(args, **kw):
    for attempt in range(10):
        try:
            return RawClient(args.host, args.port, **kw)
        except OSError:
            if attempt == 9:
                raise
            time.sleep(0.2)


# ------------------------------------------------------------------------------------------------
# Tests
# ------------------------------------------------------------------------------------------------
async def t2_handshake(args):
    async with await ws_connect(args):
        pass


async def t3_text_echo(args):
    async with await ws_connect(args) as ws:
        for n in (0, 1, 125, 126, 127, 1000, MAX_PAYLOAD):
            msg = random_text(n)
            await ws.send(msg)
            if await asyncio.wait_for(ws.recv(), 3) != msg:
                raise AssertionError(f"text {n} bytes mismatch")


async def t4_binary_echo(args):
    async with await ws_connect(args) as ws:
        for n in (0, 1, 125, 126, 127, 1000, MAX_PAYLOAD):
            msg = os.urandom(n)
            await ws.send(msg)
            if await asyncio.wait_for(ws.recv(), 3) != msg:
                raise AssertionError(f"binary {n} bytes mismatch")


async def t5_too_big(args):
    for n in (MAX_PAYLOAD + 1, 65536):
        async with await ws_connect(args) as ws:
            await ws.send(os.urandom(n))
            try:
                await asyncio.wait_for(ws.recv(), 5)
                raise AssertionError(f"{n} bytes: message echoed, expected Close 1009")
            except ConnectionClosed as e:
                if e.rcvd is None or e.rcvd.code != 1009:
                    raise AssertionError(f"{n} bytes: expected Close 1009, got {e.rcvd}")


async def t6_ping(args):
    async with await ws_connect(args) as ws:
        pong = await ws.ping(b"abc")  # resolves only when a Pong with the same payload arrives
        await asyncio.wait_for(pong, 3)


def t7_close(args):
    # (sent payload, expected code in the server's Close)
    cases = [
        (struct.pack("!H", 1000), 1000),
        (struct.pack("!H", 3000) + b"bye", 3000),
        (b"", None),
        (struct.pack("!H", 1005), 1002),  # reserved code must not be sent
        (struct.pack("!H", 999), 1002),
        (b"\x03", 1002),                  # 1-byte payload is invalid
    ]
    for payload, expected in cases:
        with raw_connect(args) as c:
            c.handshake()
            c.send_frame(OP_CLOSE, payload)
            c.expect_close(expected)
            if c.wait_server_close(2) is None:
                raise AssertionError(f"Close {payload!r}: server did not close TCP")


def t8_unmasked(args):
    with raw_connect(args) as c:
        c.handshake()
        c.send_frame(OP_TEXT, b"hello", mask=False)
        c.expect_close(1002)
        if c.wait_server_close(2) is None:
            raise AssertionError("server did not close TCP after Close 1002")


def t9_rsv_opcode(args):
    for opcode, rsv in ((OP_TEXT, 0b100), (OP_TEXT, 0b001), (0x3, 0), (0xB, 0)):
        with raw_connect(args) as c:
            c.handshake()
            c.send_frame(opcode, b"x", rsv=rsv)
            c.expect_close(1002)


async def t10_fragments(args):
    # Library: the iterable is sent as fragments, followed by an empty final frame (FIN=1)
    parts = ["Hello, ", "fragmented ", "world"]
    async with await ws_connect(args) as ws:
        await ws.send(parts)
        got = [frag async for frag in ws.recv_streaming()]
        if got[:len(parts)] != parts or "".join(got) != "".join(parts):
            raise AssertionError(f"fragments {got!r}")

    # Raw: check FIN and opcode of every echoed frame
    with raw_connect(args) as c:
        c.handshake()
        c.send_frame(OP_TEXT, b"Hel", fin=False)
        c.send_frame(OP_CONT, b"lo, ", fin=False)
        c.send_frame(OP_CONT, b"World", fin=True)
        c.expect_frame(False, OP_TEXT, b"Hel")
        c.expect_frame(False, OP_CONT, b"lo, ")
        c.expect_frame(True, OP_CONT, b"World")


def t11_ping_in_fragments(args):
    with raw_connect(args) as c:
        c.handshake()
        c.send_frame(OP_BINARY, b"\x01\x02", fin=False)
        c.send_frame(OP_PING, b"ping")
        c.send_frame(OP_CONT, b"\x03", fin=True)
        c.expect_frame(False, OP_BINARY, b"\x01\x02")
        c.expect_frame(True, OP_PONG, b"ping")
        c.expect_frame(True, OP_CONT, b"\x03")


def t12_bad_fragment_order(args):
    with raw_connect(args) as c:
        c.handshake()
        c.send_frame(OP_CONT, b"x")  # continuation without a start
        c.expect_close(1002)

    with raw_connect(args) as c:
        c.handshake()
        c.send_frame(OP_TEXT, b"a", fin=False)
        c.expect_frame(False, OP_TEXT, b"a")
        c.send_frame(OP_TEXT, b"b")  # new message before the previous one ended
        c.expect_close(1002)


def t13_bad_version(args):
    with raw_connect(args) as c:
        request, _ = c.build_request(version="8")
        c.send_raw(request)
        status, headers, _ = c.read_http_response()
        if status != 426 or headers.get("sec-websocket-version") != "13":
            raise AssertionError(f"expected 426 with Sec-WebSocket-Version: 13, got {status} {headers}")
        if c.wait_server_close(2) is None:
            raise AssertionError("server did not close after 426")


def t14_missing_key(args):
    with raw_connect(args) as c:
        request, _ = c.build_request(omit_key=True)
        c.send_raw(request)
        status, _, _ = c.read_http_response()
        if status != 400:
            raise AssertionError(f"expected 400, got {status}")


def t15_http_get(args):
    for path, expected in (("/", 200), ("/index.html", 200), ("/abc", 404)):
        with raw_connect(args) as c:
            c.send_raw(f"GET {path} HTTP/1.1\r\nHost: {args.host}\r\nConnection: keep-alive\r\n\r\n".encode())
            status, headers, body = c.read_http_response()
            if status != expected:
                raise AssertionError(f"GET {path}: expected {expected}, got {status}")
            if expected == 200 and (b"new WebSocket" not in body or "text/html" not in headers.get("content-type", "")):
                raise AssertionError("GET /: test page not returned")
            if c.wait_server_close(2) is None:
                raise AssertionError(f"GET {path}: server kept the connection open")


async def t16_concurrent(args):
    clients = []
    try:
        for _ in range(4):
            clients.append(await ws_connect(args))
        for i in range(20):
            for n, ws in enumerate(clients):
                await ws.send(f"client{n}-msg{i}")
            for n, ws in enumerate(clients):
                echo = await asyncio.wait_for(ws.recv(), 3)
                if echo != f"client{n}-msg{i}":
                    raise AssertionError(f"client {n} got {echo!r}")

        # All sockets are in use, the 5th connection should be refused
        try:
            with RawClient(args.host, args.port, timeout=3) as fifth:
                fifth.handshake()
            result = "accepted (unexpected)"
        except (ConnectionError, socket.timeout) as e:
            result = f"refused ({type(e).__name__})"
        print(f"      5th connection while 4 are open: {result}")
        if result.startswith("accepted"):
            raise AssertionError("5th connection accepted")

        await clients.pop(0).close()
        async with await ws_connect(args) as ws:  # a freed socket accepts again
            await ws.send("after")
            if await asyncio.wait_for(ws.recv(), 3) != "after":
                raise AssertionError("new connection after close failed")
    finally:
        for ws in clients:
            await ws.close()


def t17_handshake_timeout(args):
    with raw_connect(args) as c:
        elapsed = c.wait_server_close(10)
    if elapsed is None or not 4.0 <= elapsed <= 7.0:
        raise AssertionError(f"expected close after about 5 s, got {elapsed}")
    print(f"      closed after {elapsed:.2f} s")


def t18_split_request(args):
    with raw_connect(args) as c:
        request, key = c.build_request()
        for i in range(len(request)):
            c.send_raw(request[i:i + 1])
            time.sleep(0.01)
        status, headers, _ = c.read_http_response()
        if status != 101:
            raise AssertionError(f"expected 101, got {status}")
        c.check_accept(key, headers)
        c.send_frame(OP_TEXT, b"split")
        c.expect_frame(True, OP_TEXT, b"split")


def t19_pipelined_frame(args):
    with raw_connect(args) as c:
        request, key = c.build_request()
        c.send_raw(request + RawClient.frame(OP_TEXT, b"pipelined") + RawClient.frame(OP_BINARY, b"\x00\xff"))
        status, headers, _ = c.read_http_response()
        if status != 101:
            raise AssertionError(f"expected 101, got {status}")
        c.check_accept(key, headers)
        c.expect_frame(True, OP_TEXT, b"pipelined")
        c.expect_frame(True, OP_BINARY, b"\x00\xff")


async def t20_repeat(args):
    start = time.time()
    for i in range(100):
        async with await ws_connect(args) as ws:
            await ws.send(f"loop {i}")
            if await asyncio.wait_for(ws.recv(), 3) != f"loop {i}":
                raise AssertionError(f"loop {i} mismatch")
    print(f"      100 cycles in {time.time() - start:.1f} s")


async def t21_reset(args):
    # More RSTs than sockets: every socket must be recycled
    for _ in range(8):
        c = raw_connect(args)
        try:
            c.handshake()
            c.send_frame(OP_TEXT, b"x")
            c.expect_frame(True, OP_TEXT, b"x")
        finally:
            c.reset()
    await asyncio.sleep(0.5)
    async with await ws_connect(args) as ws:
        await ws.send("alive")
        if await asyncio.wait_for(ws.recv(), 3) != "alive":
            raise AssertionError("server not responding after RSTs")


async def t22_slow_reader(args):
    # Client A floods 2040-byte frames with a small receive window and never reads
    flood = raw_connect(args, rcvbuf=4096, timeout=15)
    sent = [0]
    stop = threading.Event()

    def flood_task():
        frame = RawClient.frame(OP_BINARY, os.urandom(MAX_PAYLOAD))
        try:
            while not stop.is_set():
                flood.send_raw(frame)
                sent[0] += 1
        except OSError:
            pass

    thread = threading.Thread(target=flood_task, daemon=True)
    try:
        flood.handshake()
        thread.start()
        await asyncio.sleep(2)  # let A's echo traffic back up

        # Client B must still get prompt echoes
        worst = 0.0
        async with await ws_connect(args) as ws:
            for i in range(20):
                t0 = time.time()
                await ws.send(f"B {i}")
                if await asyncio.wait_for(ws.recv(), 3) != f"B {i}":
                    raise AssertionError("client B echo mismatch")
                worst = max(worst, time.time() - t0)
        print(f"      flooding client queued {sent[0]} frames, client B worst echo {worst * 1000:.0f} ms")
        if sent[0] > 2000:
            raise AssertionError("flood was never throttled (TCP back-pressure did not happen)")
    finally:
        stop.set()
        flood.reset()
        if thread.is_alive():
            thread.join(5)


def t23_keepalive_ping(args):
    with raw_connect(args, timeout=40) as c:
        c.handshake()
        start = time.time()
        fin, opcode, payload = c.recv_frame()
        elapsed = time.time() - start
        if opcode != OP_PING:
            raise AssertionError(f"expected Ping, got opcode 0x{opcode:x}")
        print(f"      Ping received after {elapsed:.1f} s idle")
        if not 28 <= elapsed <= 35:
            raise AssertionError(f"Ping interval {elapsed:.1f} s, expected about 30 s")
        c.send_frame(OP_PONG, payload)
        c.send_frame(OP_CLOSE, struct.pack("!H", 1000))
        c.expect_close(1000)


TESTS = [
    ("T2", "Handshake (Sec-WebSocket-Accept verified)", t2_handshake, False),
    ("T3", "Text echo 0 ~ 2040 bytes", t3_text_echo, False),
    ("T4", "Binary echo 0 ~ 2040 bytes", t4_binary_echo, False),
    ("T5", "Too big message -> Close 1009", t5_too_big, False),
    ("T6", "Ping -> Pong", t6_ping, False),
    ("T7", "Close handshake and status codes", t7_close, False),
    ("T8", "Unmasked frame -> Close 1002", t8_unmasked, False),
    ("T9", "RSV bits / unknown opcode -> Close 1002", t9_rsv_opcode, False),
    ("T10", "Fragmented message echo", t10_fragments, False),
    ("T11", "Ping between fragments", t11_ping_in_fragments, False),
    ("T12", "Bad fragment order -> Close 1002", t12_bad_fragment_order, False),
    ("T13", "Version 8 -> 426", t13_bad_version, False),
    ("T14", "Missing key -> 400", t14_missing_key, False),
    ("T15", "Plain HTTP GET -> 200 / 404", t15_http_get, False),
    ("T16", "4 concurrent clients, 5th refused", t16_concurrent, False),
    ("T17", "Handshake timeout (5 s)", t17_handshake_timeout, True),
    ("T18", "Request sent byte by byte", t18_split_request, False),
    ("T19", "Frame in the same segment as the request", t19_pipelined_frame, False),
    ("T20", "100 connect / echo / close cycles", t20_repeat, False),
    ("T21", "Client reset (RST) recovery", t21_reset, False),
    ("T22", "Non-reading client does not stall others", t22_slow_reader, False),
    ("T23", "Keepalive Ping after 30 s idle", t23_keepalive_ping, True),
]


async def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="192.168.11.2")
    parser.add_argument("--port", type=int, default=80)
    parser.add_argument("--slow", action="store_true", help="run the timeout tests too")
    parser.add_argument("--only", nargs="*", help="test IDs to run, e.g. T3 T10")
    args = parser.parse_args()

    passed = failed = skipped = 0
    for tid, name, func, slow in TESTS:
        if args.only and tid not in args.only:
            continue
        if slow and not args.slow and not args.only:
            print(f"SKIP {tid:4} {name} (use --slow)")
            skipped += 1
            continue
        start = time.time()
        try:
            if asyncio.iscoroutinefunction(func):
                await func(args)
            else:
                await asyncio.to_thread(func, args)
            print(f"PASS {tid:4} {name} ({time.time() - start:.1f} s)")
            passed += 1
        except Exception as e:
            print(f"FAIL {tid:4} {name} : {type(e).__name__}: {e}")
            failed += 1
        await asyncio.sleep(0.3)

    print(f"\n{passed} passed, {failed} failed, {skipped} skipped")
    return failed


if __name__ == "__main__":
    raise SystemExit(asyncio.run(main()))
