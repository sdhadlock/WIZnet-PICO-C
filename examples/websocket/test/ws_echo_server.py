#!/usr/bin/env python3
"""
WebSocket echo server for the client example (wizchip_websocket_client).

Every text or binary message is sent back unchanged.

Requirements:
    Python 3.9 or later
    pip install websockets

Usage:
    python ws_echo_server.py                   # listen on all interfaces, port 8080
    python ws_echo_server.py --port 9000       # other port (change PORT_WEBSOCKET_SERVER of the example too)
"""

import argparse
import asyncio
import time

from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed


def log(text):
    print(f"{time.strftime('%H:%M:%S')} {text}", flush=True)


async def echo(ws):
    peer = "%s:%d" % ws.remote_address[:2]
    log(f"{peer} connected, path {ws.request.path}")
    try:
        async for message in ws:
            if isinstance(message, str):
                log(f"{peer} Text {len(message.encode())} bytes : {message[:40]}")
            else:
                log(f"{peer} Binary {len(message)} bytes")
            await ws.send(message)
    except ConnectionClosed:
        pass
    log(f"{peer} disconnected, close code {ws.close_code}")


async def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="0.0.0.0", help="address to listen on (default: all interfaces)")
    parser.add_argument("--port", type=int, default=8080)
    args = parser.parse_args()

    async with serve(echo, args.host, args.port) as server:
        log(f"WebSocket echo server listening on port {args.port}, press Ctrl+C to stop")
        await server.serve_forever()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
