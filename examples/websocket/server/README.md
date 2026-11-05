# How to Test WebSocket Server Example



## Overview

This example runs a WebSocket (RFC 6455) echo server on the WIZnet chip.

- A web browser opens `http://<board IP>/` and gets a test page. The page connects to `ws://<board IP>/` on the same port 80.
- Text and binary messages are sent back unchanged. A fragmented message is echoed fragment by fragment.
- Ping is answered with Pong. The Close handshake and status codes follow RFC 6455.
- Up to 4 clients can be connected at the same time (sockets 0 ~ 3).
- SHA-1 and Base64 for the handshake are implemented in the example, so no extra library (mbedTLS) is needed.

Limitations:

| Item | Behavior |
| --- | --- |
| `wss://` (TLS) | Not supported |
| IPv6 | Not supported (IPv4 only) |
| Message size | Up to 2040 bytes per frame. A larger frame is rejected with Close 1009 |
| Extensions, subprotocols | Not negotiated (`permessage-deflate` requests are ignored) |
| UTF-8 check of text messages | Not performed |
| Origin check | Not performed |
| 5th connection | Refused by the chip while 4 clients are connected |



## Step 1: Prepare software

The following programs are used for the test.

- [**Tera Term**][link-tera_term] (serial terminal)
- A web browser (Chrome, Edge, Firefox)
- [**Python 3**][link-python] and [**websockets**][link-websockets] (optional, for the test script)

```powershell
pip install websockets
```



## Step 2: Prepare hardware

If you are using WIZnet's PICO board, you can skip '1. Combine...'

1. If you are using WIZnet Ethernet HAT, combine it with Raspberry Pi Pico.

2. Connect an Ethernet cable to the Ethernet port of the board.

3. Connect the other end of the cable to the PC directly or through a switch, so that the PC and the board are in the same network.

4. Connect the board to the PC using a USB cable.

The test environment is as follows.

```text
PC                                    WIZnet board
IP: 192.168.11.133                    IP: 192.168.11.2
Browser / Python      Ethernet        Subnet: 255.255.255.0
                <---------------->    Gateway: 192.168.11.1
                                      WebSocket: ws://192.168.11.2:80/
```



## Step 3: Setup WebSocket Example

1. Select the board in the root `CMakeLists.txt` and check the SPI / QSPI pins in `wizchip_spi.h` in the `WIZnet-PICO-C/port/ioLibrary_Driver/inc/` directory. See the [Loopback example][link-loopback] for the details of each board.

2. Set the network configuration in `wizchip_websocket_server.c` in the `WIZnet-PICO-C/examples/websocket/server/` directory.

```cpp
/* Network */
static wiz_NetInfo g_net_info = {
    .mac = {0x00, 0x08, 0xDC, 0x12, 0x34, 0x56}, // MAC address
    .ip = {192, 168, 11, 2},                     // IP address
    .sn = {255, 255, 255, 0},                    // Subnet Mask
    .gw = {192, 168, 11, 1},                     // Gateway
    .dns = {8, 8, 8, 8},                         // DNS server
    ...
};
```

3. Change the WebSocket settings if needed.

```cpp
/* Socket */
#define WS_SOCKET_MAX_NUM 4 // Sockets 0 ~ (WS_SOCKET_MAX_NUM - 1) listen on the same port

/* Port */
#define PORT_WEBSOCKET 80

/* Timeout */
#define WS_HANDSHAKE_TIMEOUT_MS 5000  // HTTP request must be received within this time
#define WS_DISCONNECT_TIMEOUT_MS 1000 // Wait for the TCP FIN handshake
#define WS_PING_INTERVAL_MS 30000     // Send Ping when nothing is received for this time, 0 : disable
```

`WS_SOCKET_MAX_NUM` cannot be larger than the number of sockets of the chip (4 on W5100S, 8 on the other chips).



## Step 4: Build

1. After completing the configuration, click `build` in the status bar at the bottom of Visual Studio Code or press `F7` to build.

2. When the build is completed, `wizchip_websocket_server.uf2` is generated in the `WIZnet-PICO-C/build/examples/websocket/server/` directory.



## Step 5: Upload and Run

1. While pressing the BOOTSEL button of the board, power it on. The USB mass storage `RPI-RP2` is mounted.

2. Drag and drop `wizchip_websocket_server.uf2` onto `RPI-RP2`.

   An SWD debugger (J-Link, Raspberry Pi Debug Probe) can be used instead, with `wizchip_websocket_server.elf` or `.hex`.

3. Connect to the serial COM port of the board with Tera Term.

4. Reset the board. The network information and the server address are printed. The chip name in the network information (`W6300` below) depends on the board.

```text
==========================================================
 W6300 network configuration

 MAC         : 00:08:DC:12:34:56
 IP          : 192.168.11.2
 Subnet Mask : 255.255.255.0
 Gateway     : 192.168.11.1
 ...
==========================================================

 WebSocket echo server : ws://192.168.11.2:80/
 Test page             : http://192.168.11.2:80/
```



## Step 6: Test with a web browser

1. Open `http://192.168.11.2/` in a web browser. The test page connects automatically and the status becomes `open`.

2. Type a message and press `Send` or Enter. The message comes back and is shown as `< message`.

3. Press `Disconnect`. The page shows `[close] code 1000`.

The serial terminal shows each event.

```text
 0 : Connected - 192.168.11.133 : 52739
 0 : GET / -> 200
 1 : Connected - 192.168.11.133 : 21642
 0 : Disconnected
 0 : Connected - 192.168.11.133 : 24637
 0 : WebSocket open (path /)
 1 : GET /favicon.ico -> 404
 1 : Disconnected
 0 : Text 14 bytes : Hello, WIZnet!
 0 : Close 1000 received -> Close 1000
 0 : Disconnected
```

The browser also requests `/favicon.ico`, which gets 404. This does not affect the WebSocket connection.



## Step 7: Test with the test script

`WIZnet-PICO-C/examples/websocket/test/ws_test.py` checks normal operation and error handling. Normal cases use the `websockets` library, which also verifies the `Sec-WebSocket-Accept` value. Protocol violations are sent with a plain socket.

```powershell
cd WIZnet-PICO-C/examples/websocket/test
python ws_test.py                      # about 10 s
python ws_test.py --slow               # also the timeout tests, about 50 s
python ws_test.py --host 192.168.11.2  # set the board address
python ws_test.py --only T3 T10        # selected tests
```

| ID | Test | Expected result |
| --- | --- | --- |
| T2 | Handshake | Connected, `Sec-WebSocket-Accept` is correct |
| T3 / T4 | Text / binary echo of 0, 1, 125, 126, 127, 1000, 2040 bytes | Same data comes back |
| T5 | 2041 bytes, 64 KiB message | Close 1009 |
| T6 | Ping `abc` | Pong `abc` |
| T7 | Close 1000, 3000, no code, 1005, 999, 1-byte payload | Close with the same code (1000, 3000, no code), or 1002 for invalid codes. Server closes TCP |
| T8 | Unmasked frame | Close 1002 |
| T9 | RSV bit set, opcode 0x3 / 0xB | Close 1002 |
| T10 | Fragmented message | Echoed fragment by fragment |
| T11 | Ping between fragments | Pong, message not broken |
| T12 | Continuation without start, new message inside a fragmented one | Close 1002 |
| T13 | `Sec-WebSocket-Version: 8` | 426 with `Sec-WebSocket-Version: 13` |
| T14 | No `Sec-WebSocket-Key` | 400 |
| T15 | `GET /`, `GET /index.html`, `GET /abc` | 200, 200, 404, then the server closes the connection |
| T16 | 4 clients at the same time, then a 5th | 4 clients work independently, the 5th is refused |
| T17 | TCP connect without a request (`--slow`) | Closed after 5 s |
| T18 | Request sent 1 byte every 10 ms | Handshake succeeds |
| T19 | Request and the first frames in one segment | Frames are echoed |
| T20 | 100 connect / echo / close cycles | All succeed |
| T21 | 8 clients reset (RST) the connection | Server keeps working |
| T22 | A client floods frames and never reads | Other clients still get prompt echoes |
| T23 | No traffic for 30 s (`--slow`) | Server sends Ping |



## Test results

Test environment:

| Item | Value |
| --- | --- |
| PC | Windows 11, Python 3.11.9, websockets 15.0.1 |
| Date | 2026-11-05 |

Result of `python ws_test.py --slow`: **22 passed, 0 failed**.

Test page (Step 6) in Chrome and Edge: connected, `Hello, WIZnet!`, a Korean and emoji text (27 bytes UTF-8) and a 2000-byte text were echoed, and Disconnect showed `[close] code 1000`.

| ID | Measured |
| --- | --- |
| T16 | 5th connection: refused (`ConnectionRefusedError`) |
| T17 | Closed after 4.99 s |
| T20 | 100 cycles in 0.4 ~ 0.7 s |
| T22 | Flooding client stopped after about 40 frames (TCP back-pressure), worst echo time of the other client 7 ~ 15 ms |
| T23 | Ping after 30.0 s |



## How it works

- **Connection state** : each socket has its own state (`IDLE` → `HTTP` → `OPEN` → `DISCONNECT`) and a 2 KB receive buffer. A frame is processed only when it has been received completely.
- **Handshake** : `Sec-WebSocket-Accept` = Base64(SHA-1(`Sec-WebSocket-Key` + `258EAFA5-E914-47DA-95CA-C5AB0DC85B11`)). The protocol code is in `examples/websocket/websocket.c` and does not call the socket API.
- **No blocking in the main loop** : `send()` of ioLibrary waits until the previous SEND completes and the TX buffer has room. The example checks `Sn_IR_SENDOK` and `getSn_TX_FSR()` first and keeps the frame for the next loop if the client is not reading. For the same reason, the example issues the DISCON command directly instead of calling `disconnect()`, which waits for the client.
- **LISTEN** : the example issues the LISTEN command directly instead of calling `listen()`. `listen()` of ioLibrary closes the socket if a SYN arrives right after the command (Sn_SR is already `SOCK_SYNRECV`), and the client gets RST.
- **Protocol error** : the server sends a Close frame with the status code and closes the TCP connection without waiting for the client's Close frame (RFC 6455 section 7.1.7).



<!--
Link
-->

[link-tera_term]: https://osdn.net/projects/ttssh2/releases/
[link-python]: https://www.python.org/downloads/
[link-websockets]: https://pypi.org/project/websockets/
[link-loopback]: https://github.com/WIZnet-ioNIC/WIZnet-PICO-C/tree/main/examples/loopback
