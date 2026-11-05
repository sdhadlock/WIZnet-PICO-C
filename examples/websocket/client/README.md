# How to Test WebSocket Client Example



## Overview

This example runs a WebSocket (RFC 6455) client on the WIZnet chip.

- The client connects to a WebSocket server on the PC (`ws://192.168.11.133:8080/`), sends the text message `Hello, WIZnet! #n` every second and prints what the server sends back.
- After 10 messages the client closes the connection with Close 1000 and connects again 3 s later. It also reconnects 3 s after a failed connection or a disconnection.
- Ping from the server is answered with Pong. A Close frame from the server is answered with the same status code.
- The handshake response is checked: status 101, `Upgrade`, `Connection` and `Sec-WebSocket-Accept`.
- `Sec-WebSocket-Key`, the masking key of every frame and the local port are random values from `pico_rand`.
- SHA-1 and Base64 for the handshake are in `examples/websocket/websocket.c`, shared with the [WebSocket server example][link-websocket_server]. No extra library (mbedTLS) is needed.

Limitations:

| Item | Behavior |
| --- | --- |
| `wss://` (TLS) | Not supported |
| IPv6 | Not supported (IPv4 only) |
| Server address | IP address only, no DNS lookup |
| Received message size | Up to 2040 bytes per frame. A larger frame is rejected with Close 1009 |
| Extensions, subprotocols | Not requested. A response that selects one is rejected |
| UTF-8 check of text messages | Not performed |



## Step 1: Prepare software

The following programs are used for the test.

- [**Tera Term**][link-tera_term] (serial terminal)
- [**Python 3**][link-python] and [**websockets**][link-websockets] (WebSocket server on the PC)
- [**pyserial**][link-pyserial] (optional, for the serial log check of the test script)

```powershell
pip install websockets pyserial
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
ws_echo_server.py     Ethernet        Subnet: 255.255.255.0
port 8080       <---------------->    Gateway: 192.168.11.1
                                      Client of ws://192.168.11.133:8080/
```



## Step 3: Setup WebSocket Example

1. Select the board in the root `CMakeLists.txt` and check the SPI / QSPI pins in `wizchip_spi.h` in the `WIZnet-PICO-C/port/ioLibrary_Driver/inc/` directory. See the [Loopback example][link-loopback] for the details of each board.

2. Set the network configuration in `wizchip_websocket_client.c` in the `WIZnet-PICO-C/examples/websocket/client/` directory.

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

3. Set the address of the WebSocket server. This is the IP address of the PC that runs `ws_echo_server.py`.

```cpp
/* WebSocket server */
static uint8_t g_ws_server_ip[4] = {192, 168, 11, 133}; // PC running the WebSocket server
```

```cpp
/* Port */
#define PORT_WEBSOCKET_SERVER 8080

/* WebSocket */
#define WS_SERVER_PATH "/"
#define WS_SEND_INTERVAL_MS 1000 // Send a text message at this interval
#define WS_SEND_COUNT 10         // Messages per connection, then the client closes with Close 1000. 0 : no limit
```

4. Change the timeouts if needed.

```cpp
/* Timeout */
#define WS_CONNECT_TIMEOUT_MS 5000    // TCP connection must be established within this time
#define WS_HANDSHAKE_TIMEOUT_MS 5000  // "101 Switching Protocols" must be received within this time
#define WS_CLOSE_TIMEOUT_MS 1000      // Wait for the server's Close frame and TCP FIN after the Close handshake starts
#define WS_DISCONNECT_TIMEOUT_MS 1000 // Wait for the TCP FIN handshake
#define WS_RECONNECT_DELAY_MS 3000    // Wait before connecting again
```



## Step 4: Build

1. After completing the configuration, click `build` in the status bar at the bottom of Visual Studio Code or press `F7` to build.

2. When the build is completed, `wizchip_websocket_client.uf2` is generated in the `WIZnet-PICO-C/build/examples/websocket/client/` directory.



## Step 5: Run the WebSocket server on the PC

Start the echo server in `WIZnet-PICO-C/examples/websocket/test/`. It sends every message back unchanged.

```powershell
cd WIZnet-PICO-C/examples/websocket/test
python ws_echo_server.py
```

The board connects to the PC, so the PC must accept incoming TCP connections on port 8080. If Windows Defender Firewall asks about Python, allow access. If the board keeps printing `Connect failed` or `Connect timeout`, check the firewall.

Any other WebSocket server can be used instead, as long as it accepts `ws://` (not `wss://`) and the IP address, port and path match Step 3.



## Step 6: Upload and Run

1. While pressing the BOOTSEL button of the board, power it on. The USB mass storage `RPI-RP2` is mounted.

2. Drag and drop `wizchip_websocket_client.uf2` onto `RPI-RP2`.

   An SWD debugger (J-Link, Raspberry Pi Debug Probe) can be used instead, with `wizchip_websocket_client.elf` or `.hex`.

3. Connect to the serial COM port of the board with Tera Term.

4. Reset the board. After the network information, the client connects to the server and sends a message every second. The chip name in the network information (`W6300` below) depends on the board.

```text
==========================================================
 W6300 network configuration

 MAC         : 00:08:DC:12:34:56
 IP          : 192.168.11.2
 Subnet Mask : 255.255.255.0
 Gateway     : 192.168.11.1
 ...
==========================================================

 WebSocket server : ws://192.168.11.133:8080/
 Connecting to 192.168.11.133 : 8080
 Connected
 WebSocket open (path /)
 Send Text 17 bytes : Hello, WIZnet! #1
 Recv Text 17 bytes : Hello, WIZnet! #1
 Send Text 17 bytes : Hello, WIZnet! #2
 Recv Text 17 bytes : Hello, WIZnet! #2
 ...
 Send Text 18 bytes : Hello, WIZnet! #10
 Recv Text 18 bytes : Hello, WIZnet! #10
 10 messages sent -> Close 1000
 Close 1000 received
 Disconnected
 Reconnect in 3 s
 Connecting to 192.168.11.133 : 8080
 ...
```

`ws_echo_server.py` shows the same messages.

```text
13:25:39 192.168.11.2:59658 connected, path /
13:25:39 192.168.11.2:59658 Text 17 bytes : Hello, WIZnet! #1
13:25:40 192.168.11.2:59658 Text 17 bytes : Hello, WIZnet! #2
...
13:25:48 192.168.11.2:59658 Text 18 bytes : Hello, WIZnet! #10
13:25:49 192.168.11.2:59658 disconnected, close code 1000
13:25:52 192.168.11.2:63595 connected, path /
```

If the server is not running, the client prints `Connect failed` and tries again every 3 s.



## Step 7: Test with the test script

`WIZnet-PICO-C/examples/websocket/test/ws_client_test.py` is a test WebSocket server. It answers each connection of the board in a different way (normal, wrong handshake, protocol errors, Close and TCP FIN / RST from the server) and checks what the client sends back. With `--serial`, it also checks the serial log of the board.

Stop `ws_echo_server.py` first, because both use port 8080. Close Tera Term if `--serial` is used.

```powershell
cd WIZnet-PICO-C/examples/websocket/test
python ws_client_test.py                   # about 2 minutes
python ws_client_test.py --serial COM9     # also check the serial log (COM port of the board)
python ws_client_test.py --slow            # also C6, about 15 s more
python ws_client_test.py --only C3 C10     # selected tests
```

| ID | Test | Expected result |
| --- | --- | --- |
| C1 | Handshake request | `GET / HTTP/1.1`, `Host`, `Upgrade`, `Connection`, `Sec-WebSocket-Version: 13`, 16-byte Base64 key, then `Hello, WIZnet! #1` |
| C2 | Messages and echo | `#1`, `#2`, `#3` every 1 s, masked with different keys. Echoed text and binary are printed |
| C3 | Ping with 0, 3, 125 bytes, unsolicited Pong | Pong with the same payload. Unsolicited Pong is ignored |
| C4 | Close 1000, 3000 with reason, no code, 999, 1005, 1-byte payload | Close with the same code (1000, 3000, no code), or 1002 for invalid codes. FIN right after the server's FIN |
| C5 | Server keeps TCP open after the Close handshake | Client closes TCP after 1 s |
| C6 | 10 messages (`--slow`) | Close 1000 from the client 1 s after the 10th message |
| C7 | HTTP 404 | TCP closed without frames, reconnect after 3 s |
| C8 | Wrong `Sec-WebSocket-Accept` | TCP closed without frames |
| C9 | No `Upgrade`, `Connection: close`, `Sec-WebSocket-Extensions`, `Sec-WebSocket-Protocol` in the response | TCP closed without frames |
| C10 | No response | TCP closed after 5 s |
| C11 | Response sent 1 byte every 10 ms | Handshake succeeds |
| C12 | Response and a Ping in one segment | Pong |
| C13 | Masked frame from the server | Close 1002 |
| C14 | RSV bit set, opcode 0x3, fragmented Ping | Close 1002 |
| C15 | 2041-byte message | Close 1009 |
| C16 | Text 125, 126, 2040 bytes, binary 2040 bytes | Received, connection kept |
| C17 | Fragmented message with a Ping in between, continuation without start, new message inside a fragmented one | Pong and all fragments received, Close 1002 for the wrong orders |
| C18 | Server sends FIN without Close | Client closes TCP, reconnects after 3 s |
| C19 | Server sends RST | Client reconnects after 3 s |
| C20 | No server listening for 6 s | `Connect failed`, connected within 3 s after the server listens again |
| C21 | All connections of the run | Every `Sec-WebSocket-Key` and local port is different |



## Test results

Test environment:

| Item | Value |
| --- | --- |
| PC | Windows 11, Python 3.11.9, websockets 15.0.1 |
| Date | 2026-11-05 |

Result of `python ws_client_test.py --serial COM9 --slow`: **21 passed, 0 failed**.

| ID | Measured |
| --- | --- |
| C2 | Message interval 1.00 s, every masking key different |
| C4 | Client FIN 1 ms after the server's FIN |
| C5 | Client FIN 1.00 s after the Close handshake |
| C6 | Close 1000 1.00 s after the 10th message |
| C7, C18, C19 | Reconnected after 3.0 s |
| C10 | TCP closed after 5.00 s |
| C21 | 36 connections, all keys and local ports different (ports 50531 ~ 64318) |

With `ws_echo_server.py`, the client repeated connect, 10 messages, Close 1000 and reconnect without errors.



## How it works

- **Connection state** : `IDLE` → `CONNECTING` → `HANDSHAKE` → `OPEN` → `CLOSING` → `DISCONNECT` → `IDLE`. The receive buffer is 2 KB and a frame is processed only when it has been received completely.
- **Connect** : the example issues the CONNECT command directly instead of calling `connect()`, which blocks until the connection is established or the chip's retransmission timeout expires. The example gives up after 5 s.
- **Handshake** : the expected `Sec-WebSocket-Accept` is Base64(SHA-1(`Sec-WebSocket-Key` + `258EAFA5-E914-47DA-95CA-C5AB0DC85B11`)). If the response is not valid, the client closes the TCP connection without a Close frame, because the WebSocket connection was never established.
- **Masking** : every client frame is masked with a new random 4-byte key (RFC 6455 section 5.3). A masked frame from the server is a protocol error.
- **Close** : after the Close handshake, the client waits for the server to close the TCP connection first (RFC 6455 section 7.1.1) and closes it itself after 1 s.
- **Protocol error** : the client sends a Close frame with the status code and closes the TCP connection without waiting for the server's Close frame (RFC 6455 section 7.1.7).
- **No blocking in the main loop** : like the server example, the client checks `Sn_IR_SENDOK` and `getSn_TX_FSR()` before `send()`, and issues the DISCON command directly instead of calling `disconnect()`.



<!--
Link
-->

[link-tera_term]: https://osdn.net/projects/ttssh2/releases/
[link-python]: https://www.python.org/downloads/
[link-websockets]: https://pypi.org/project/websockets/
[link-pyserial]: https://pypi.org/project/pyserial/
[link-loopback]: https://github.com/WIZnet-ioNIC/WIZnet-PICO-C/tree/main/examples/loopback
[link-websocket_server]: https://github.com/WIZnet-ioNIC/WIZnet-PICO-C/tree/main/examples/websocket/server
