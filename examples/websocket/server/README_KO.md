# WebSocket 서버 예제 테스트 방법

## 개요

이 예제는 WIZnet 칩에서 WebSocket(RFC 6455) 에코 서버를 실행합니다.

- 웹 브라우저로 `http://<보드 IP>/`에 접속하면 테스트 페이지가 열립니다. 이 페이지는 같은 포트 80의 `ws://<보드 IP>/`에 연결합니다.
- 텍스트와 바이너리 메시지를 그대로 돌려줍니다. 조각난(fragmented) 메시지는 조각 단위로 돌려줍니다.
- Ping에는 Pong으로 응답하며, Close 핸드셰이크와 상태 코드는 RFC 6455를 따릅니다.
- 동시에 최대 4개 클라이언트가 연결할 수 있습니다(소켓 0 ~ 3).
- 핸드셰이크에 필요한 SHA-1과 Base64를 예제 안에 구현했으므로 mbedTLS 같은 추가 라이브러리가 필요 없습니다.

제약 사항은 다음과 같습니다.

| 항목 | 동작 |
| --- | --- |
| `wss://` (TLS) | 지원하지 않음 |
| IPv6 | 지원하지 않음 (IPv4 전용) |
| 메시지 크기 | 프레임당 최대 2040 바이트. 더 크면 Close 1009로 거부 |
| 확장, 서브프로토콜 | 협상하지 않음 (`permessage-deflate` 요청은 무시) |
| 텍스트 메시지의 UTF-8 검사 | 하지 않음 |
| Origin 검사 | 하지 않음 |
| 5번째 연결 | 4개가 연결된 동안에는 칩이 거부 |

## Step 1: 소프트웨어 준비

테스트에는 다음 프로그램을 사용합니다.

- [**Tera Term**][link-tera_term] (시리얼 터미널)
- 웹 브라우저 (Chrome, Edge, Firefox)
- [**Python 3**][link-python]과 [**websockets**][link-websockets] (선택, 테스트 스크립트용)

```powershell
pip install websockets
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
Browser / Python      Ethernet        Subnet: 255.255.255.0
                <---------------->    Gateway: 192.168.11.1
                                      WebSocket: ws://192.168.11.2:80/
```

## Step 3: WebSocket 예제 설정

1. 루트 `CMakeLists.txt`에서 보드를 선택하고, `WIZnet-PICO-C/port/ioLibrary_Driver/inc/` 디렉터리의 `wizchip_spi.h`에서 SPI / QSPI 핀을 확인합니다. 보드별 설정은 [Loopback 예제][link-loopback]를 참고합니다.

2. `WIZnet-PICO-C/examples/websocket/server/` 디렉터리의 `wizchip_websocket_server.c`에서 네트워크 설정을 변경합니다.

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

3. 필요하면 WebSocket 설정을 변경합니다.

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

`WS_SOCKET_MAX_NUM`은 칩의 소켓 수(W5100S는 4개, 나머지 칩은 8개)보다 클 수 없습니다.

## Step 4: 빌드

1. 설정을 마친 후 Visual Studio Code 하단 상태 표시줄의 `build`를 클릭하거나 `F7` 키를 눌러 빌드합니다.

2. 빌드가 끝나면 `WIZnet-PICO-C/build/examples/websocket/server/` 디렉터리에 `wizchip_websocket_server.uf2`가 생성됩니다.

## Step 5: 업로드 및 실행

1. 보드의 BOOTSEL 버튼을 누른 상태로 전원을 켜면 USB 대용량 저장장치 `RPI-RP2`가 마운트됩니다.

2. `wizchip_websocket_server.uf2`를 `RPI-RP2`로 드래그 앤 드롭합니다.

   SWD 디버거(J-Link, Raspberry Pi Debug Probe)로 `wizchip_websocket_server.elf` 또는 `.hex`를 써도 됩니다.

3. Tera Term으로 보드의 시리얼 COM 포트에 연결합니다.

4. 보드를 Reset하면 네트워크 정보와 서버 주소가 출력됩니다. 네트워크 정보의 칩 이름(아래 예시는 `W6300`)은 보드에 따라 다릅니다.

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

## Step 6: 웹 브라우저로 테스트

1. 웹 브라우저로 `http://192.168.11.2/`에 접속합니다. 테스트 페이지가 자동으로 연결하고 상태가 `open`으로 바뀝니다.

2. 메시지를 입력하고 `Send`나 Enter를 누르면 같은 메시지가 `< message` 형태로 돌아옵니다.

3. `Disconnect`를 누르면 페이지에 `[close] code 1000`이 표시됩니다.

시리얼 터미널에는 각 이벤트가 출력됩니다.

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

브라우저는 `/favicon.ico`도 요청하며 404 응답을 받습니다. WebSocket 연결에는 영향이 없습니다.

## Step 7: 테스트 스크립트로 테스트

`WIZnet-PICO-C/examples/websocket/test/ws_test.py`는 정상 동작과 에러 처리를 확인합니다. 정상 경로는 `websockets` 라이브러리로 테스트하며, 이 라이브러리가 `Sec-WebSocket-Accept` 값도 검증합니다. 프로토콜 위반은 일반 소켓으로 프레임을 직접 만들어 보냅니다.

```powershell
cd WIZnet-PICO-C/examples/websocket/test
python ws_test.py                      # 약 10초
python ws_test.py --slow               # 타임아웃 테스트 포함, 약 50초
python ws_test.py --host 192.168.11.2  # 보드 주소 지정
python ws_test.py --only T3 T10        # 일부 테스트만
```

| ID | 테스트 | 기대 결과 |
| --- | --- | --- |
| T2 | 핸드셰이크 | 연결 성공, `Sec-WebSocket-Accept` 값 일치 |
| T3 / T4 | 0, 1, 125, 126, 127, 1000, 2040 바이트 텍스트 / 바이너리 에코 | 같은 데이터가 돌아옴 |
| T5 | 2041 바이트, 64 KiB 메시지 | Close 1009 |
| T6 | Ping `abc` | Pong `abc` |
| T7 | Close 1000, 3000, 코드 없음, 1005, 999, 1바이트 페이로드 | 같은 코드(1000, 3000, 코드 없음)로 Close, 잘못된 코드에는 1002. 서버가 TCP 종료 |
| T8 | 마스크 없는 프레임 | Close 1002 |
| T9 | RSV 비트 설정, opcode 0x3 / 0xB | Close 1002 |
| T10 | 조각난 메시지 | 조각 단위로 에코 |
| T11 | 조각 사이의 Ping | Pong 응답, 메시지 손상 없음 |
| T12 | 시작 없는 계속 프레임, 조각 메시지 도중의 새 메시지 | Close 1002 |
| T13 | `Sec-WebSocket-Version: 8` | 426 + `Sec-WebSocket-Version: 13` |
| T14 | `Sec-WebSocket-Key` 없음 | 400 |
| T15 | `GET /`, `GET /index.html`, `GET /abc` | 200, 200, 404 응답 후 서버가 연결 종료 |
| T16 | 4개 동시 연결 후 5번째 연결 | 4개가 독립적으로 동작, 5번째는 거부 |
| T17 | TCP 연결 후 요청을 보내지 않음 (`--slow`) | 5초 후 종료 |
| T18 | 요청을 10 ms마다 1바이트씩 전송 | 핸드셰이크 성공 |
| T19 | 요청과 첫 프레임을 한 세그먼트로 전송 | 프레임이 에코됨 |
| T20 | 연결-에코-종료 100회 반복 | 모두 성공 |
| T21 | 클라이언트 8개가 RST로 연결을 끊음 | 서버가 계속 동작 |
| T22 | 한 클라이언트가 프레임을 계속 보내고 읽지 않음 | 다른 클라이언트의 에코가 지연 없이 동작 |
| T23 | 30초 동안 통신 없음 (`--slow`) | 서버가 Ping 전송 |

## 테스트 결과

테스트 환경은 다음과 같습니다.

| 항목 | 값 |
| --- | --- |
| PC | Windows 11, Python 3.11.9, websockets 15.0.1 |
| 날짜 | 2026-11-05 |

`python ws_test.py --slow` 결과: **22개 통과, 0개 실패**.

Chrome과 Edge에서 테스트 페이지(Step 6)도 확인했습니다. 연결 후 `Hello, WIZnet!`, 한글·이모지 텍스트(UTF-8 27 바이트), 2000 바이트 텍스트가 모두 에코되었고, Disconnect를 누르면 `[close] code 1000`이 표시되었습니다.

| ID | 측정값 |
| --- | --- |
| T16 | 5번째 연결: 거부됨 (`ConnectionRefusedError`) |
| T17 | 4.99초 후 종료 |
| T20 | 100회에 0.4 ~ 0.7초 |
| T22 | 수신하지 않는 클라이언트는 약 40 프레임 후 TCP 백프레셔로 멈춤, 다른 클라이언트의 최대 에코 시간 7 ~ 15 ms |
| T23 | 30.0초 후 Ping 수신 |

## 동작 방식

- **연결 상태**: 소켓마다 상태(`IDLE` → `HTTP` → `OPEN` → `DISCONNECT`)와 2 KB 수신 버퍼를 따로 가집니다. 프레임은 전부 수신된 뒤에 처리합니다.
- **핸드셰이크**: `Sec-WebSocket-Accept` = Base64(SHA-1(`Sec-WebSocket-Key` + `258EAFA5-E914-47DA-95CA-C5AB0DC85B11`)). 프로토콜 코드는 `examples/websocket/websocket.c`에 있으며 소켓 API를 호출하지 않습니다.
- **메인 루프 블로킹 방지**: ioLibrary의 `send()`는 이전 SEND가 끝나고 TX 버퍼에 공간이 생길 때까지 기다립니다. 이 예제는 `Sn_IR_SENDOK`와 `getSn_TX_FSR()`를 먼저 확인하고, 클라이언트가 데이터를 읽지 않으면 프레임을 다음 루프로 미룹니다. 같은 이유로 클라이언트 응답을 기다리는 `disconnect()` 대신 DISCON 명령을 직접 내립니다.
- **LISTEN**: `listen()` 대신 LISTEN 명령을 직접 내립니다. ioLibrary의 `listen()`은 명령 직후 SYN이 도착해 Sn_SR이 이미 `SOCK_SYNRECV`이면 소켓을 닫아 버리고, 클라이언트는 RST를 받습니다.
- **프로토콜 에러**: 서버는 상태 코드를 담은 Close 프레임을 보낸 뒤, 클라이언트의 Close를 기다리지 않고 TCP 연결을 종료합니다(RFC 6455 7.1.7절).

<!--
Link
-->

[link-tera_term]: https://osdn.net/projects/ttssh2/releases/
[link-python]: https://www.python.org/downloads/
[link-websockets]: https://pypi.org/project/websockets/
[link-loopback]: https://github.com/WIZnet-ioNIC/WIZnet-PICO-C/tree/main/examples/loopback
