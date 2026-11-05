# WebSocket 클라이언트 예제 테스트 방법

## 개요

이 예제는 WIZnet 칩에서 WebSocket(RFC 6455) 클라이언트를 실행합니다.

- PC의 WebSocket 서버(`ws://192.168.11.133:8080/`)에 접속해 1초마다 `Hello, WIZnet! #n` 텍스트 메시지를 보내고, 서버가 보낸 메시지를 출력합니다.
- 메시지 10개를 보내면 Close 1000으로 연결을 닫고 3초 뒤 다시 접속합니다. 연결에 실패하거나 연결이 끊긴 경우에도 3초 뒤 다시 접속합니다.
- 서버의 Ping에는 Pong으로 응답하고, 서버의 Close에는 같은 상태 코드로 응답합니다.
- 핸드셰이크 응답의 상태 코드 101, `Upgrade`, `Connection`, `Sec-WebSocket-Accept`를 검사합니다.
- `Sec-WebSocket-Key`, 프레임마다 쓰는 마스킹 키, 로컬 포트는 `pico_rand`로 만든 난수입니다.
- 핸드셰이크에 필요한 SHA-1과 Base64는 [WebSocket 서버 예제][link-websocket_server]와 함께 쓰는 `examples/websocket/websocket.c`에 있습니다. mbedTLS 같은 추가 라이브러리가 필요 없습니다.

제약 사항은 다음과 같습니다.

| 항목 | 동작 |
| --- | --- |
| `wss://` (TLS) | 지원하지 않음 |
| IPv6 | 지원하지 않음 (IPv4 전용) |
| 서버 주소 | IP 주소만 지원, DNS 조회 없음 |
| 받는 메시지 크기 | 프레임당 최대 2040 바이트. 더 크면 Close 1009로 거부 |
| 확장, 서브프로토콜 | 요청하지 않음. 응답에서 선택하면 연결 거부 |
| 텍스트 메시지의 UTF-8 검사 | 하지 않음 |

## Step 1: 소프트웨어 준비

테스트에는 다음 프로그램을 사용합니다.

- [**Tera Term**][link-tera_term] (시리얼 터미널)
- [**Python 3**][link-python]과 [**websockets**][link-websockets] (PC의 WebSocket 서버)
- [**pyserial**][link-pyserial] (선택, 테스트 스크립트의 시리얼 로그 확인용)

```powershell
pip install websockets pyserial
```

## Step 2: 하드웨어 준비

WIZnet의 PICO 보드를 사용한다면 1번은 건너뜁니다.

1. WIZnet Ethernet HAT를 사용한다면 Raspberry Pi Pico와 결합합니다.

2. 보드의 Ethernet 포트에 Ethernet 케이블을 연결합니다.

3. PC와 보드가 같은 네트워크에 있도록 케이블의 반대쪽을 PC에 직접 연결하거나 스위치를 통해 연결합니다.

4. USB 케이블로 보드를 PC에 연결합니다.

테스트 환경은 다음과 같습니다.

```text
PC                                    WIZnet board
IP: 192.168.11.133                    IP: 192.168.11.2
ws_echo_server.py     Ethernet        Subnet: 255.255.255.0
port 8080       <---------------->    Gateway: 192.168.11.1
                                      Client of ws://192.168.11.133:8080/
```

## Step 3: WebSocket 예제 설정

1. 루트 `CMakeLists.txt`에서 보드를 선택하고, `WIZnet-PICO-C/port/ioLibrary_Driver/inc/` 디렉터리의 `wizchip_spi.h`에서 SPI / QSPI 핀을 확인합니다. 보드별 설정은 [Loopback 예제][link-loopback]를 참고합니다.

2. `WIZnet-PICO-C/examples/websocket/client/` 디렉터리의 `wizchip_websocket_client.c`에서 네트워크 설정을 변경합니다.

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

3. WebSocket 서버 주소를 설정합니다. `ws_echo_server.py`를 실행하는 PC의 IP 주소입니다.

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

4. 필요하면 타임아웃을 변경합니다.

```cpp
/* Timeout */
#define WS_CONNECT_TIMEOUT_MS 5000    // TCP connection must be established within this time
#define WS_HANDSHAKE_TIMEOUT_MS 5000  // "101 Switching Protocols" must be received within this time
#define WS_CLOSE_TIMEOUT_MS 1000      // Wait for the server's Close frame and TCP FIN after the Close handshake starts
#define WS_DISCONNECT_TIMEOUT_MS 1000 // Wait for the TCP FIN handshake
#define WS_RECONNECT_DELAY_MS 3000    // Wait before connecting again
```

## Step 4: 빌드

1. 설정을 마친 후 Visual Studio Code 하단 상태 표시줄의 `build`를 클릭하거나 `F7` 키를 눌러 빌드합니다.

2. 빌드가 끝나면 `WIZnet-PICO-C/build/examples/websocket/client/` 디렉터리에 `wizchip_websocket_client.uf2`가 생성됩니다.

## Step 5: PC에서 WebSocket 서버 실행

`WIZnet-PICO-C/examples/websocket/test/`의 에코 서버를 실행합니다. 받은 메시지를 그대로 돌려줍니다.

```powershell
cd WIZnet-PICO-C/examples/websocket/test
python ws_echo_server.py
```

보드가 PC로 접속하므로 PC가 8080 포트로 들어오는 TCP 연결을 받을 수 있어야 합니다. Windows Defender 방화벽이 Python에 대해 물으면 액세스를 허용합니다. 보드가 계속 `Connect failed`나 `Connect timeout`을 출력하면 방화벽 설정을 확인합니다.

`ws://`(`wss://` 아님)를 받는 다른 WebSocket 서버를 써도 됩니다. IP 주소, 포트, 경로를 Step 3과 맞추면 됩니다.

## Step 6: 업로드 및 실행

1. 보드의 BOOTSEL 버튼을 누른 상태로 전원을 켜면 USB 대용량 저장장치 `RPI-RP2`가 마운트됩니다.

2. `wizchip_websocket_client.uf2`를 `RPI-RP2`로 드래그 앤 드롭합니다.

   SWD 디버거(J-Link, Raspberry Pi Debug Probe)로 `wizchip_websocket_client.elf` 또는 `.hex`를 써도 됩니다.

3. Tera Term으로 보드의 시리얼 COM 포트에 연결합니다.

4. 보드를 Reset하면 네트워크 정보가 출력된 뒤 서버에 접속해 1초마다 메시지를 보냅니다. 네트워크 정보의 칩 이름(아래 예시는 `W6300`)은 보드에 따라 다릅니다.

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

`ws_echo_server.py`에도 같은 메시지가 출력됩니다.

```text
13:25:39 192.168.11.2:59658 connected, path /
13:25:39 192.168.11.2:59658 Text 17 bytes : Hello, WIZnet! #1
13:25:40 192.168.11.2:59658 Text 17 bytes : Hello, WIZnet! #2
...
13:25:48 192.168.11.2:59658 Text 18 bytes : Hello, WIZnet! #10
13:25:49 192.168.11.2:59658 disconnected, close code 1000
13:25:52 192.168.11.2:63595 connected, path /
```

서버가 실행 중이 아니면 클라이언트는 `Connect failed`를 출력하고 3초마다 다시 시도합니다.

## Step 7: 테스트 스크립트로 테스트

`WIZnet-PICO-C/examples/websocket/test/ws_client_test.py`는 테스트용 WebSocket 서버입니다. 보드가 접속할 때마다 다른 방식으로 응답하고(정상, 잘못된 핸드셰이크, 프로토콜 위반, 서버의 Close와 TCP FIN / RST) 클라이언트가 보내는 내용을 확인합니다. `--serial`을 주면 보드의 시리얼 로그도 확인합니다.

두 스크립트 모두 8080 포트를 쓰므로 `ws_echo_server.py`는 먼저 종료합니다. `--serial`을 쓸 때는 Tera Term도 닫습니다.

```powershell
cd WIZnet-PICO-C/examples/websocket/test
python ws_client_test.py                   # 약 2분
python ws_client_test.py --serial COM9     # 시리얼 로그도 확인 (보드의 COM 포트)
python ws_client_test.py --slow            # C6 포함, 약 15초 추가
python ws_client_test.py --only C3 C10     # 일부 테스트만
```

| ID | 테스트 | 기대 결과 |
| --- | --- | --- |
| C1 | 핸드셰이크 요청 | `GET / HTTP/1.1`, `Host`, `Upgrade`, `Connection`, `Sec-WebSocket-Version: 13`, 16바이트 Base64 키, 이어서 `Hello, WIZnet! #1` |
| C2 | 메시지와 에코 | `#1`, `#2`, `#3`이 1초 간격, 서로 다른 키로 마스킹. 에코된 텍스트와 바이너리를 출력 |
| C3 | 0, 3, 125바이트 Ping, 요청하지 않은 Pong | 같은 페이로드의 Pong. 요청하지 않은 Pong은 무시 |
| C4 | Close 1000, 이유를 붙인 3000, 코드 없음, 999, 1005, 1바이트 페이로드 | 같은 코드(1000, 3000, 코드 없음)로 Close, 잘못된 코드에는 1002. 서버의 FIN 직후 FIN |
| C5 | Close 핸드셰이크 뒤 서버가 TCP를 닫지 않음 | 1초 뒤 클라이언트가 TCP 종료 |
| C6 | 메시지 10개 (`--slow`) | 10번째 메시지 1초 뒤 클라이언트가 Close 1000 전송 |
| C7 | HTTP 404 | 프레임 없이 TCP 종료, 3초 뒤 재접속 |
| C8 | 잘못된 `Sec-WebSocket-Accept` | 프레임 없이 TCP 종료 |
| C9 | 응답에 `Upgrade` 없음, `Connection: close`, `Sec-WebSocket-Extensions`, `Sec-WebSocket-Protocol` | 프레임 없이 TCP 종료 |
| C10 | 응답 없음 | 5초 뒤 TCP 종료 |
| C11 | 응답을 10 ms마다 1바이트씩 전송 | 핸드셰이크 성공 |
| C12 | 응답과 Ping을 한 세그먼트로 전송 | Pong |
| C13 | 서버가 마스킹한 프레임 | Close 1002 |
| C14 | RSV 비트 설정, opcode 0x3, 조각난 Ping | Close 1002 |
| C15 | 2041바이트 메시지 | Close 1009 |
| C16 | 125, 126, 2040바이트 텍스트, 2040바이트 바이너리 | 수신, 연결 유지 |
| C17 | 중간에 Ping이 있는 조각 메시지, 시작 없는 계속 프레임, 조각 메시지 도중의 새 메시지 | Pong 응답과 모든 조각 수신, 잘못된 순서에는 Close 1002 |
| C18 | 서버가 Close 없이 FIN 전송 | 클라이언트가 TCP 종료, 3초 뒤 재접속 |
| C19 | 서버가 RST 전송 | 3초 뒤 재접속 |
| C20 | 6초 동안 서버가 listen하지 않음 | `Connect failed`, 서버가 다시 listen하면 3초 안에 접속 |
| C21 | 전체 실행 동안의 모든 연결 | `Sec-WebSocket-Key`와 로컬 포트가 모두 다름 |

## 테스트 결과

테스트 환경은 다음과 같습니다.

| 항목 | 값 |
| --- | --- |
| PC | Windows 11, Python 3.11.9, websockets 15.0.1 |
| 날짜 | 2026-11-05 |

`python ws_client_test.py --serial COM9 --slow` 결과: **21개 통과, 0개 실패**.

| ID | 측정값 |
| --- | --- |
| C2 | 메시지 간격 1.00초, 마스킹 키가 모두 다름 |
| C4 | 서버 FIN 1 ms 뒤 클라이언트 FIN |
| C5 | Close 핸드셰이크 1.00초 뒤 클라이언트 FIN |
| C6 | 10번째 메시지 1.00초 뒤 Close 1000 |
| C7, C18, C19 | 3.0초 뒤 재접속 |
| C10 | 5.00초 뒤 TCP 종료 |
| C21 | 연결 36개, 키와 로컬 포트가 모두 다름 (포트 50531 ~ 64318) |

`ws_echo_server.py`와 함께 실행했을 때도 접속, 메시지 10개, Close 1000, 재접속이 오류 없이 반복되었습니다.

## 동작 방식

- **연결 상태**: `IDLE` → `CONNECTING` → `HANDSHAKE` → `OPEN` → `CLOSING` → `DISCONNECT` → `IDLE`. 수신 버퍼는 2 KB이며 프레임은 전부 수신된 뒤에 처리합니다.
- **접속**: `connect()`는 연결되거나 칩의 재전송 타임아웃이 끝날 때까지 블로킹하므로, CONNECT 명령을 직접 내리고 5초가 지나면 포기합니다.
- **핸드셰이크**: 기대하는 `Sec-WebSocket-Accept` = Base64(SHA-1(`Sec-WebSocket-Key` + `258EAFA5-E914-47DA-95CA-C5AB0DC85B11`)). 응답이 잘못되면 WebSocket 연결이 성립하지 않은 것이므로 Close 프레임 없이 TCP 연결만 닫습니다.
- **마스킹**: 클라이언트가 보내는 모든 프레임을 새 4바이트 난수 키로 마스킹합니다(RFC 6455 5.3절). 서버가 마스킹한 프레임은 프로토콜 에러입니다.
- **Close**: Close 핸드셰이크 뒤에는 서버가 먼저 TCP를 닫기를 기다리고(RFC 6455 7.1.1절), 1초가 지나면 클라이언트가 닫습니다.
- **프로토콜 에러**: 상태 코드를 담은 Close 프레임을 보낸 뒤, 서버의 Close를 기다리지 않고 TCP 연결을 종료합니다(RFC 6455 7.1.7절).
- **메인 루프 블로킹 방지**: 서버 예제와 마찬가지로 `send()` 전에 `Sn_IR_SENDOK`와 `getSn_TX_FSR()`를 확인하고, `disconnect()` 대신 DISCON 명령을 직접 내립니다.

<!--
Link
-->

[link-tera_term]: https://osdn.net/projects/ttssh2/releases/
[link-python]: https://www.python.org/downloads/
[link-websockets]: https://pypi.org/project/websockets/
[link-pyserial]: https://pypi.org/project/pyserial/
[link-loopback]: https://github.com/WIZnet-ioNIC/WIZnet-PICO-C/tree/main/examples/loopback
[link-websocket_server]: https://github.com/WIZnet-ioNIC/WIZnet-PICO-C/tree/main/examples/websocket/server
