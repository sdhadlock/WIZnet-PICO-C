/**
    Copyright (c) 2026 WIZnet Co.,Ltd

    SPDX-License-Identifier: BSD-3-Clause
*/

/**
    ----------------------------------------------------------------------------------------------------
    Includes
    ----------------------------------------------------------------------------------------------------
*/
#include <stdio.h>
#include <string.h>

#include "port_common.h"

#include "wizchip_conf.h"
#include "wizchip_spi.h"

#include "socket.h"

#include "websocket.h"
#include "web_page.h"

/**
    ----------------------------------------------------------------------------------------------------
    Macros
    ----------------------------------------------------------------------------------------------------
*/
/* Buffer */
#define ETHERNET_BUF_MAX_SIZE (1024 * 2)

/* Socket */
#define WS_SOCKET_MAX_NUM 4 // Sockets 0 ~ (WS_SOCKET_MAX_NUM - 1) listen on the same port

/* Port */
#define PORT_WEBSOCKET 80

/* Timeout */
#define WS_HANDSHAKE_TIMEOUT_MS 5000  // HTTP request must be received within this time
#define WS_DISCONNECT_TIMEOUT_MS 1000 // Wait for the TCP FIN handshake
#define WS_PING_INTERVAL_MS 30000     // Send Ping when nothing is received for this time, 0 : disable

/* Log */
#define WS_LOG_TEXT_MAX_LEN 32

_Static_assert(WS_SOCKET_MAX_NUM <= _WIZCHIP_SOCK_NUM_, "WS_SOCKET_MAX_NUM exceeds the number of sockets");

/**
    ----------------------------------------------------------------------------------------------------
    Variables
    ----------------------------------------------------------------------------------------------------
*/
/* Network */
static wiz_NetInfo g_net_info = {
    .mac = {0x00, 0x08, 0xDC, 0x12, 0x34, 0x56}, // MAC address
    .ip = {192, 168, 11, 2},                     // IP address
    .sn = {255, 255, 255, 0},                    // Subnet Mask
    .gw = {192, 168, 11, 1},                     // Gateway
    .dns = {8, 8, 8, 8},                         // DNS server
#if _WIZCHIP_ > W5500
    .lla = {
        0xfe, 0x80, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x02, 0x08, 0xdc, 0xff,
        0xfe, 0x57, 0x57, 0x25
    },             // Link Local Address
    .gua = {
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    },             // Global Unicast Address
    .sn6 = {
        0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0xff, 0xff,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    },             // IPv6 Prefix
    .gw6 = {
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    },             // Gateway IPv6 Address
    .dns6 = {
        0x20, 0x01, 0x48, 0x60,
        0x48, 0x60, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x88, 0x88
    },             // DNS6 server
    .ipmode = NETINFO_STATIC_ALL
#else
    .dhcp = NETINFO_STATIC
#endif
};

/* WebSocket */
typedef enum {
    WS_CONN_IDLE = 0,  // Listening, no client
    WS_CONN_HTTP,      // TCP connected, receiving the HTTP request
    WS_CONN_OPEN,      // Handshake done, exchanging frames
    WS_CONN_DISCONNECT // TCP FIN sent, waiting for SOCK_CLOSED
} ws_conn_state_t;

typedef struct {
    ws_conn_state_t state;
    uint8_t rx_buf[WS_RX_BUF_SIZE + 1]; // +1 : ws_parse_http_request() writes '\0' at rx_buf[rx_len]
    uint16_t rx_len;
    bool frag_active; // Fragmented message in progress
    bool tx_started;  // At least one SEND command has been issued on this connection
    uint32_t state_ms; // Time the current state was entered
    uint32_t idle_ms;  // Time of the last received data or the last Ping sent
} ws_conn_t;

static ws_conn_t g_ws_conn[WS_SOCKET_MAX_NUM];

static uint8_t g_ws_tx_buf[ETHERNET_BUF_MAX_SIZE] = {
    0,
};

/**
    ----------------------------------------------------------------------------------------------------
    Functions
    ----------------------------------------------------------------------------------------------------
*/
/* WebSocket server */
static void websocket_server_run(uint8_t sn);

/* Connection */
static void ws_conn_reset(ws_conn_t *conn);
static void ws_conn_set_state(ws_conn_t *conn, ws_conn_state_t state);
static int32_t ws_conn_recv(uint8_t sn, ws_conn_t *conn);
static void ws_conn_consume(ws_conn_t *conn, uint16_t len);
static void ws_conn_disconnect(uint8_t sn, ws_conn_t *conn);
static void ws_conn_drain(uint8_t sn);
static void ws_conn_abort(uint8_t sn, ws_conn_t *conn, const char *reason);
static void ws_conn_check_timeout(uint8_t sn, ws_conn_t *conn);

/* HTTP */
static void ws_process_http(uint8_t sn, ws_conn_t *conn);
static void ws_send_http_response(uint8_t sn, ws_conn_t *conn, const char *status, const char *extra_header,
                                  const char *content_type, const char *body);

/* Frame */
static void ws_process_frames(uint8_t sn, ws_conn_t *conn);
static bool ws_handle_frame(uint8_t sn, ws_conn_t *conn, ws_frame_t *frame);
static void ws_fail_connection(uint8_t sn, ws_conn_t *conn, uint16_t code);

/* Send */
static bool ws_tx_ready(uint8_t sn, ws_conn_t *conn, uint16_t len);
static int32_t ws_send_frame(uint8_t sn, ws_conn_t *conn, bool fin, uint8_t opcode, const uint8_t *payload, uint16_t len);
static int32_t ws_send_close_frame(uint8_t sn, ws_conn_t *conn, uint16_t code);
static int32_t ws_send_all(uint8_t sn, ws_conn_t *conn, const uint8_t *buf, uint16_t len);

/* Utility */
static uint32_t ws_millis(void);
static void ws_print_frame(uint8_t sn, const ws_frame_t *frame);

/**
    ----------------------------------------------------------------------------------------------------
    Main
    ----------------------------------------------------------------------------------------------------
*/
int main() {
    /* Initialize */
    uint8_t sn;

    stdio_init_all();

    sleep_ms(3000);

    printf("==========================================================\n");
    printf("Compiled @ %s, %s\n", __DATE__, __TIME__);
    printf("==========================================================\n");

    wizchip_spi_initialize();
    wizchip_cris_initialize();
    wizchip_reset();
    wizchip_initialize();
    wizchip_check();

    network_initialize(g_net_info);

    /* Get network information */
    print_network_information(g_net_info);

    for (sn = 0; sn < WS_SOCKET_MAX_NUM; sn++) {
        ws_conn_reset(&g_ws_conn[sn]);
    }

    printf(" WebSocket echo server : ws://%d.%d.%d.%d:%d/\n",
           g_net_info.ip[0], g_net_info.ip[1], g_net_info.ip[2], g_net_info.ip[3], PORT_WEBSOCKET);
    printf(" Test page             : http://%d.%d.%d.%d:%d/\n",
           g_net_info.ip[0], g_net_info.ip[1], g_net_info.ip[2], g_net_info.ip[3], PORT_WEBSOCKET);

    /* Infinite loop */
    while (1) {
        for (sn = 0; sn < WS_SOCKET_MAX_NUM; sn++) {
            websocket_server_run(sn);
        }
    }
}

/**
    ----------------------------------------------------------------------------------------------------
    Functions
    ----------------------------------------------------------------------------------------------------
*/
/* WebSocket server */
static void websocket_server_run(uint8_t sn) {
    ws_conn_t *conn = &g_ws_conn[sn];
    uint8_t status = getSn_SR(sn);
    uint8_t dest_ip[4];
    uint16_t dest_port;
    int8_t retval;

    switch (status) {
    case SOCK_ESTABLISHED:
    case SOCK_CLOSE_WAIT:
        if (conn->state == WS_CONN_IDLE) {
            getSn_DIPR(sn, dest_ip);
            dest_port = getSn_DPORT(sn);

            printf(" %d : Connected - %d.%d.%d.%d : %d\n", sn, dest_ip[0], dest_ip[1], dest_ip[2], dest_ip[3], dest_port);

            setSn_IR(sn, Sn_IR_CON);
            ws_conn_set_state(conn, WS_CONN_HTTP);
        }

        if (conn->state == WS_CONN_DISCONNECT) {
            ws_conn_drain(sn);
            break;
        }

        if (ws_conn_recv(sn, conn) < 0) {
            ws_conn_abort(sn, conn, "recv error");

            return;
        }

        if (conn->state == WS_CONN_HTTP) {
            ws_process_http(sn, conn);
        }

        /* A frame may arrive together with the HTTP request, so this is not "else if" */
        if (conn->state == WS_CONN_OPEN) {
            ws_process_frames(sn, conn);
        }

        /* The client sent FIN and every received byte has been handled */
        if ((status == SOCK_CLOSE_WAIT) && (conn->state != WS_CONN_IDLE) && (conn->state != WS_CONN_DISCONNECT) &&
            (getSn_RX_RSR(sn) == 0)) {
            printf(" %d : Closed by client\n", sn);

            ws_conn_disconnect(sn, conn);
        }
        break;

    case SOCK_INIT:
        /*
            Same command as listen(), but the result is checked on the next loop.
            listen() of ioLibrary reads Sn_SR once right after the command and closes the socket
            if it is not SOCK_LISTEN. When a SYN arrives at that moment, Sn_SR is already SOCK_SYNRECV
            and the client gets RST.
        */
        setSn_CR(sn, Sn_CR_LISTEN);

        while (getSn_CR(sn))
            ;
        break;

    case SOCK_CLOSED:
        if (conn->state != WS_CONN_IDLE) {
            printf(" %d : Disconnected\n", sn);
        }

        ws_conn_reset(conn);

        if ((retval = socket(sn, Sn_MR_TCP, PORT_WEBSOCKET, SF_TCP_NODELAY)) != sn) {
            printf(" %d : socket error : %d\n", sn, retval);
        }
        break;

    default:
        /* SOCK_LISTEN, SOCK_SYNRECV, SOCK_FIN_WAIT, SOCK_TIME_WAIT, SOCK_LAST_ACK ... */
        if (conn->state == WS_CONN_DISCONNECT) {
            ws_conn_drain(sn);
        }
        break;
    }

    ws_conn_check_timeout(sn, conn);
}

/* Connection */
static void ws_conn_reset(ws_conn_t *conn) {
    conn->state = WS_CONN_IDLE;
    conn->rx_len = 0;
    conn->frag_active = false;
    conn->tx_started = false;
    conn->state_ms = 0;
    conn->idle_ms = 0;
}

static void ws_conn_set_state(ws_conn_t *conn, ws_conn_state_t state) {
    conn->state = state;
    conn->state_ms = ws_millis();
}

static int32_t ws_conn_recv(uint8_t sn, ws_conn_t *conn) {
    uint16_t size = (uint16_t)getSn_RX_RSR(sn);
    uint16_t space = WS_RX_BUF_SIZE - conn->rx_len;
    int32_t retval;

    /* recv() blocks while the RX buffer is empty, so call it only when data is waiting */
    if ((size == 0) || (space == 0)) {
        return 0;
    }

    if (size > space) {
        size = space;
    }

    if ((retval = recv(sn, conn->rx_buf + conn->rx_len, size)) <= 0) {
        return retval;
    }

    conn->rx_len += (uint16_t)retval;
    conn->idle_ms = ws_millis();

    return retval;
}

static void ws_conn_consume(ws_conn_t *conn, uint16_t len) {
    if (len >= conn->rx_len) {
        conn->rx_len = 0;

        return;
    }

    memmove(conn->rx_buf, conn->rx_buf + len, conn->rx_len - len);
    conn->rx_len -= len;
}

static void ws_conn_disconnect(uint8_t sn, ws_conn_t *conn) {
    /*
        Same command as disconnect(), but does not wait for SOCK_CLOSED.
        disconnect() of ioLibrary blocks until the client answers, which would stall the other sockets.
        ws_conn_check_timeout() closes the socket if the FIN handshake does not finish.
    */
    setSn_CR(sn, Sn_CR_DISCON);

    while (getSn_CR(sn))
        ;

    ws_conn_set_state(conn, WS_CONN_DISCONNECT);
}

static void ws_conn_drain(uint8_t sn) {
    uint16_t size = (uint16_t)getSn_RX_RSR(sn);

    /*
        Discard data the client is still sending after our FIN, so that its FIN can follow.
        recv() cannot be used here because it closes the socket in states other than ESTABLISHED / CLOSE_WAIT.
    */
    if (size > 0) {
        wiz_recv_ignore(sn, size);
        setSn_CR(sn, Sn_CR_RECV);

        while (getSn_CR(sn))
            ;
    }
}

static void ws_conn_abort(uint8_t sn, ws_conn_t *conn, const char *reason) {
    printf(" %d : %s, socket closed\n", sn, reason);

    close(sn);
    ws_conn_reset(conn);
}

static void ws_conn_check_timeout(uint8_t sn, ws_conn_t *conn) {
    uint32_t elapsed = ws_millis() - conn->state_ms;

    switch (conn->state) {
    case WS_CONN_HTTP:
        if (elapsed >= WS_HANDSHAKE_TIMEOUT_MS) {
            printf(" %d : Handshake timeout\n", sn);

            ws_conn_disconnect(sn, conn);
        }
        break;

    case WS_CONN_DISCONNECT:
        /* close() releases the socket without sending FIN, so it is used only as the last step */
        if (elapsed >= WS_DISCONNECT_TIMEOUT_MS) {
            ws_conn_abort(sn, conn, "Disconnect timeout");
        }
        break;

    case WS_CONN_OPEN:
#if WS_PING_INTERVAL_MS > 0
        /* If the client is gone, the chip's TCP retransmission timeout closes the socket */
        if ((ws_millis() - conn->idle_ms >= WS_PING_INTERVAL_MS) && ws_tx_ready(sn, conn, WS_FRAME_HEADER_MAX_SIZE)) {
            printf(" %d : Idle for %d s -> Ping\n", sn, WS_PING_INTERVAL_MS / 1000);

            if (ws_send_frame(sn, conn, true, WS_OPCODE_PING, NULL, 0) < 0) {
                ws_conn_abort(sn, conn, "send error");

                return;
            }

            conn->idle_ms = ws_millis();
        }
#endif
        break;

    default:
        break;
    }
}

/* HTTP */
static void ws_process_http(uint8_t sn, ws_conn_t *conn) {
    ws_http_request_t req;
    uint16_t len;

    switch (ws_parse_http_request(conn->rx_buf, conn->rx_len, &req)) {
    case WS_HTTP_INCOMPLETE:
        if (conn->rx_len >= WS_RX_BUF_SIZE) {
            printf(" %d : HTTP request too large -> 400\n", sn);

            ws_send_http_response(sn, conn, "400 Bad Request", "", "text/plain", "400 Bad Request");
        }
        break;

    case WS_HTTP_UPGRADE:
        len = ws_build_handshake_response(req.key, g_ws_tx_buf, sizeof(g_ws_tx_buf));

        if (ws_send_all(sn, conn, g_ws_tx_buf, len) < 0) {
            ws_conn_abort(sn, conn, "send error");

            return;
        }

        printf(" %d : WebSocket open (path %s)\n", sn, req.path);

        /* Keep any frame that arrived together with the request */
        ws_conn_consume(conn, req.header_len);
        conn->frag_active = false;
        conn->idle_ms = ws_millis();
        ws_conn_set_state(conn, WS_CONN_OPEN);
        break;

    case WS_HTTP_GET:
        if ((strcmp(req.path, "/") == 0) || (strcmp(req.path, "/index.html") == 0)) {
            printf(" %d : GET %s -> 200\n", sn, req.path);

            ws_send_http_response(sn, conn, "200 OK", "", "text/html", index_page);
        } else {
            printf(" %d : GET %s -> 404\n", sn, req.path);

            ws_send_http_response(sn, conn, "404 Not Found", "", "text/plain", "404 Not Found");
        }
        break;

    case WS_HTTP_BAD_VERSION:
        printf(" %d : Unsupported WebSocket version -> 426\n", sn);

        ws_send_http_response(sn, conn, "426 Upgrade Required", "Sec-WebSocket-Version: " WS_VERSION "\r\n",
                              "text/plain", "426 Upgrade Required");
        break;

    case WS_HTTP_BAD_REQUEST:
    default:
        printf(" %d : Bad request -> 400\n", sn);

        ws_send_http_response(sn, conn, "400 Bad Request", "", "text/plain", "400 Bad Request");
        break;
    }
}

static void ws_send_http_response(uint8_t sn, ws_conn_t *conn, const char *status, const char *extra_header,
                                  const char *content_type, const char *body) {
    uint16_t body_len = (uint16_t)strlen(body);
    int len;

    len = snprintf((char *)g_ws_tx_buf, sizeof(g_ws_tx_buf),
                   "HTTP/1.1 %s\r\n"
                   "%s"
                   "Content-Type: %s\r\n"
                   "Content-Length: %d\r\n"
                   "Connection: close\r\n"
                   "\r\n",
                   status, extra_header, content_type, body_len);

    if ((ws_send_all(sn, conn, g_ws_tx_buf, (uint16_t)len) < 0) ||
        (ws_send_all(sn, conn, (const uint8_t *)body, body_len) < 0)) {
        ws_conn_abort(sn, conn, "send error");

        return;
    }

    /* "Connection: close" : the server closes the connection after the response */
    ws_conn_disconnect(sn, conn);
}

/* Frame */
static void ws_process_frames(uint8_t sn, ws_conn_t *conn) {
    ws_frame_t frame;
    int32_t retval;

    while ((conn->rx_len > 0) && (conn->state == WS_CONN_OPEN)) {
        retval = ws_parse_frame(conn->rx_buf, conn->rx_len, true, &frame);

        /* Wait for the rest of the frame */
        if (retval == 0) {
            break;
        }

        if (retval < 0) {
            printf(" %d : %s -> Close %ld\n", sn,
                   (-retval == WS_CLOSE_TOO_BIG) ? "Message too big" : "Protocol error", -retval);

            ws_fail_connection(sn, conn, (uint16_t)(-retval));
            break;
        }

        /* TX buffer is full, keep the frame and retry on the next loop */
        if (!ws_handle_frame(sn, conn, &frame)) {
            break;
        }

        ws_conn_consume(conn, (uint16_t)retval);
    }
}

static bool ws_handle_frame(uint8_t sn, ws_conn_t *conn, ws_frame_t *frame) {
    uint16_t code = 0;
    uint16_t recv_code = 0;

    switch (frame->opcode) {
    case WS_OPCODE_TEXT:
    case WS_OPCODE_BINARY:
    case WS_OPCODE_CONT:
        /* Continuation is allowed only inside a fragmented message, Text / Binary only outside */
        if ((frame->opcode == WS_OPCODE_CONT) != conn->frag_active) {
            printf(" %d : Unexpected %s frame -> Close %d\n", sn,
                   (frame->opcode == WS_OPCODE_CONT) ? "continuation" : "data", WS_CLOSE_PROTOCOL_ERROR);

            ws_fail_connection(sn, conn, WS_CLOSE_PROTOCOL_ERROR);

            return true;
        }

        if (!ws_tx_ready(sn, conn, WS_FRAME_HEADER_MAX_SIZE + frame->payload_len)) {
            return false;
        }

        ws_unmask_payload(frame);
        ws_print_frame(sn, frame);

        /* Echo with the same opcode and FIN, so a fragmented message is echoed fragment by fragment */
        if (ws_send_frame(sn, conn, frame->fin, frame->opcode, frame->payload, frame->payload_len) < 0) {
            ws_conn_abort(sn, conn, "send error");

            return true;
        }

        conn->frag_active = !frame->fin;
        break;

    case WS_OPCODE_PING:
        if (!ws_tx_ready(sn, conn, WS_FRAME_HEADER_MAX_SIZE + frame->payload_len)) {
            return false;
        }

        ws_unmask_payload(frame);

        printf(" %d : Ping %d bytes -> Pong\n", sn, frame->payload_len);

        if (ws_send_frame(sn, conn, true, WS_OPCODE_PONG, frame->payload, frame->payload_len) < 0) {
            ws_conn_abort(sn, conn, "send error");
        }
        break;

    case WS_OPCODE_PONG:
        printf(" %d : Pong\n", sn);
        break;

    case WS_OPCODE_CLOSE:
        if (!ws_tx_ready(sn, conn, WS_FRAME_HEADER_MAX_SIZE + 2)) {
            return false;
        }

        ws_unmask_payload(frame);

        /* Reply with the same status code, or 1002 if it is invalid */
        if (frame->payload_len >= 2) {
            recv_code = ((uint16_t)frame->payload[0] << 8) | frame->payload[1];
            code = ws_is_valid_close_code(recv_code) ? recv_code : WS_CLOSE_PROTOCOL_ERROR;
        } else if (frame->payload_len == 1) {
            code = WS_CLOSE_PROTOCOL_ERROR;
        }

        printf(" %d : Close %d received -> Close %d\n", sn, recv_code, code);

        if (ws_send_close_frame(sn, conn, code) < 0) {
            ws_conn_abort(sn, conn, "send error");

            return true;
        }

        /* The server closes the TCP connection first (RFC 6455 section 7.1.1) */
        ws_conn_disconnect(sn, conn);
        break;

    default:
        break;
    }

    return true;
}

static void ws_fail_connection(uint8_t sn, ws_conn_t *conn, uint16_t code) {
    /*
        RFC 6455 section 7.1.7 : send a Close frame, then close the TCP connection
        without waiting for the client's Close frame. The rest of the stream is not parsed.
        If the client is not reading and the Close frame cannot be queued, only FIN is sent.
    */
    if (ws_tx_ready(sn, conn, WS_FRAME_HEADER_MAX_SIZE + 2) && (ws_send_close_frame(sn, conn, code) < 0)) {
        ws_conn_abort(sn, conn, "send error");

        return;
    }

    conn->rx_len = 0;
    ws_conn_disconnect(sn, conn);
}

/* Send */
static bool ws_tx_ready(uint8_t sn, ws_conn_t *conn, uint16_t len) {
    /*
        send() of ioLibrary waits until the previous SEND command completes and the TX buffer has room.
        Check both first so that one client that stops reading cannot stall the other sockets.
    */
    if (conn->tx_started && !(getSn_IR(sn) & Sn_IR_SENDOK)) {
        return false;
    }

    return (uint16_t)getSn_TX_FSR(sn) >= len;
}

static int32_t ws_send_frame(uint8_t sn, ws_conn_t *conn, bool fin, uint8_t opcode, const uint8_t *payload, uint16_t len) {
    uint16_t header_len;

    header_len = ws_build_frame_header(g_ws_tx_buf, fin, opcode, len);

    if (len > 0) {
        memcpy(g_ws_tx_buf + header_len, payload, len);
    }

    return ws_send_all(sn, conn, g_ws_tx_buf, header_len + len);
}

static int32_t ws_send_close_frame(uint8_t sn, ws_conn_t *conn, uint16_t code) {
    uint8_t payload[2];

    /* code 0 : Close frame without status code */
    payload[0] = (uint8_t)(code >> 8);
    payload[1] = (uint8_t)(code & 0xFF);

    return ws_send_frame(sn, conn, true, WS_OPCODE_CLOSE, payload, (code != 0) ? 2 : 0);
}

static int32_t ws_send_all(uint8_t sn, ws_conn_t *conn, const uint8_t *buf, uint16_t len) {
    uint16_t sent = 0;
    int32_t retval;

    while (sent < len) {
        if ((retval = send(sn, (uint8_t *)buf + sent, len - sent)) < 0) {
            return retval;
        }

        sent += (uint16_t)retval; // SOCK_BUSY (0) : retry
    }

    conn->tx_started = true;

    return sent;
}

/* Utility */
static uint32_t ws_millis(void) {
    return to_ms_since_boot(get_absolute_time());
}

static void ws_print_frame(uint8_t sn, const ws_frame_t *frame) {
    const char *type;
    uint16_t text_len;

    if (frame->opcode == WS_OPCODE_TEXT) {
        type = "Text";
    } else if (frame->opcode == WS_OPCODE_BINARY) {
        type = "Binary";
    } else {
        type = "Continuation";
    }

    printf(" %d : %s%s %d bytes", sn, type, frame->fin ? "" : " (FIN=0)", frame->payload_len);

    /* Print the beginning of text messages only, printing every byte slows down the loop */
    if (frame->opcode == WS_OPCODE_TEXT) {
        text_len = (frame->payload_len > WS_LOG_TEXT_MAX_LEN) ? WS_LOG_TEXT_MAX_LEN : frame->payload_len;

        printf(" : %.*s%s", text_len, (const char *)frame->payload, (frame->payload_len > text_len) ? "..." : "");
    }

    printf("\n");
}
