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

#include "pico/rand.h"

#include "wizchip_conf.h"
#include "wizchip_spi.h"

#include "socket.h"

#include "websocket.h"

/**
    ----------------------------------------------------------------------------------------------------
    Macros
    ----------------------------------------------------------------------------------------------------
*/
/* Buffer */
#define ETHERNET_BUF_MAX_SIZE (1024 * 2)

/* Socket */
#define SOCKET_WEBSOCKET 0

/* Port */
#define PORT_WEBSOCKET_SERVER 8080
#define PORT_LOCAL_BASE 49152 // Local port is chosen at random in 49152 ~ 65535
#define PORT_LOCAL_RANGE 16384

/* WebSocket */
#define WS_SERVER_PATH "/"
#define WS_SEND_INTERVAL_MS 1000 // Send a text message at this interval
#define WS_SEND_COUNT 10         // Messages per connection, then the client closes with Close 1000. 0 : no limit
#define WS_MESSAGE_MAX_LEN 64

/* Timeout */
#define WS_CONNECT_TIMEOUT_MS 5000    // TCP connection must be established within this time
#define WS_HANDSHAKE_TIMEOUT_MS 5000  // "101 Switching Protocols" must be received within this time
#define WS_CLOSE_TIMEOUT_MS 1000      // Wait for the server's Close frame and TCP FIN after the Close handshake starts
#define WS_DISCONNECT_TIMEOUT_MS 1000 // Wait for the TCP FIN handshake
#define WS_RECONNECT_DELAY_MS 3000    // Wait before connecting again

/* Log */
#define WS_LOG_TEXT_MAX_LEN 32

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

/* WebSocket server */
static uint8_t g_ws_server_ip[4] = {192, 168, 11, 133}; // PC running the WebSocket server

/* WebSocket */
typedef enum {
    WS_CLIENT_IDLE = 0,   // Socket closed, waiting to connect
    WS_CLIENT_CONNECTING, // SYN sent, waiting for SOCK_ESTABLISHED
    WS_CLIENT_HANDSHAKE,  // HTTP request sent, waiting for "101 Switching Protocols"
    WS_CLIENT_OPEN,       // Handshake done, exchanging frames
    WS_CLIENT_CLOSING,    // Close frame sent or received, waiting for the server to close TCP
    WS_CLIENT_DISCONNECT  // TCP FIN sent, waiting for SOCK_CLOSED
} ws_client_state_t;

typedef struct {
    ws_client_state_t state;
    uint8_t rx_buf[WS_RX_BUF_SIZE];
    uint16_t rx_len;
    char key[WS_KEY_LEN + 1]; // Sec-WebSocket-Key of the current connection
    bool frag_active;         // Fragmented message in progress
    bool tx_started;          // At least one SEND command has been issued on this connection
    bool close_sent;
    bool close_received;
    uint32_t send_count;         // Text messages sent on this connection
    uint32_t send_ms;            // Time of the last text message
    uint32_t state_ms;           // Time the current state was entered
    uint32_t reconnect_delay_ms; // Delay in WS_CLIENT_IDLE before connecting
} ws_client_t;

static ws_client_t g_ws_client;

static uint8_t g_ws_tx_buf[ETHERNET_BUF_MAX_SIZE] = {
    0,
};

/**
    ----------------------------------------------------------------------------------------------------
    Functions
    ----------------------------------------------------------------------------------------------------
*/
/* WebSocket client */
static void websocket_client_run(uint8_t sn);

/* Connection */
static void ws_client_reset(ws_client_t *client, uint32_t reconnect_delay_ms);
static void ws_client_set_state(ws_client_t *client, ws_client_state_t state);
static void ws_client_connect(uint8_t sn, ws_client_t *client);
static int32_t ws_client_recv(uint8_t sn, ws_client_t *client);
static void ws_client_consume(ws_client_t *client, uint16_t len);
static void ws_client_disconnect(uint8_t sn, ws_client_t *client);
static void ws_client_drain(uint8_t sn);
static void ws_client_abort(uint8_t sn, ws_client_t *client, const char *reason);
static void ws_client_check_timeout(uint8_t sn, ws_client_t *client);

/* Handshake */
static void ws_send_handshake_request(uint8_t sn, ws_client_t *client);
static void ws_process_handshake(uint8_t sn, ws_client_t *client);

/* Frame */
static void ws_process_frames(uint8_t sn, ws_client_t *client);
static bool ws_handle_frame(uint8_t sn, ws_client_t *client, ws_frame_t *frame);
static void ws_fail_connection(uint8_t sn, ws_client_t *client, uint16_t code);
static void ws_send_message(uint8_t sn, ws_client_t *client);

/* Send */
static bool ws_tx_ready(uint8_t sn, ws_client_t *client, uint16_t len);
static int32_t ws_send_frame(uint8_t sn, ws_client_t *client, bool fin, uint8_t opcode, const uint8_t *payload, uint16_t len);
static int32_t ws_send_close_frame(uint8_t sn, ws_client_t *client, uint16_t code);
static int32_t ws_send_all(uint8_t sn, ws_client_t *client, const uint8_t *buf, uint16_t len);

/* Utility */
static uint32_t ws_millis(void);
static void ws_print_frame(const char *direction, uint8_t opcode, bool fin, const uint8_t *payload, uint16_t len);

/**
    ----------------------------------------------------------------------------------------------------
    Main
    ----------------------------------------------------------------------------------------------------
*/
int main() {
    /* Initialize */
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

    printf(" WebSocket server : ws://%d.%d.%d.%d:%d%s\n",
           g_ws_server_ip[0], g_ws_server_ip[1], g_ws_server_ip[2], g_ws_server_ip[3], PORT_WEBSOCKET_SERVER, WS_SERVER_PATH);

    /* Connect right away */
    ws_client_reset(&g_ws_client, 0);

    /* Infinite loop */
    while (1) {
        websocket_client_run(SOCKET_WEBSOCKET);
    }
}

/**
    ----------------------------------------------------------------------------------------------------
    Functions
    ----------------------------------------------------------------------------------------------------
*/
/* WebSocket client */
static void websocket_client_run(uint8_t sn) {
    ws_client_t *client = &g_ws_client;
    uint8_t status = getSn_SR(sn);

    switch (client->state) {
    case WS_CLIENT_IDLE:
        if (ws_millis() - client->state_ms >= client->reconnect_delay_ms) {
            ws_client_connect(sn, client);
        }
        break;

    case WS_CLIENT_CONNECTING:
        if ((status == SOCK_ESTABLISHED) || (status == SOCK_CLOSE_WAIT)) {
            printf(" Connected\n");

            ws_send_handshake_request(sn, client);
        } else if (status == SOCK_CLOSED) {
            /* RST from the server (no server on the port) or the chip's retransmission timeout */
            printf(" Connect failed\n");

            ws_client_reset(client, WS_RECONNECT_DELAY_MS);
        }
        break;

    case WS_CLIENT_DISCONNECT:
        if (status == SOCK_CLOSED) {
            printf(" Disconnected\n");

            ws_client_reset(client, WS_RECONNECT_DELAY_MS);
        } else {
            ws_client_drain(sn);
        }
        break;

    default:
        /* WS_CLIENT_HANDSHAKE, WS_CLIENT_OPEN, WS_CLIENT_CLOSING */
        if (status == SOCK_CLOSED) {
            /* RST from the server or the chip's retransmission timeout */
            printf(" Connection reset\n");

            ws_client_reset(client, WS_RECONNECT_DELAY_MS);
            break;
        }

        if (ws_client_recv(sn, client) < 0) {
            ws_client_abort(sn, client, "recv error");
            break;
        }

        if (client->state == WS_CLIENT_HANDSHAKE) {
            ws_process_handshake(sn, client);
        }

        /* A frame may arrive together with the response, so this is not "else if" */
        if ((client->state == WS_CLIENT_OPEN) || (client->state == WS_CLIENT_CLOSING)) {
            ws_process_frames(sn, client);
        }

        if (client->state == WS_CLIENT_OPEN) {
            ws_send_message(sn, client);
        }

        /* The server sent FIN and every received byte has been handled */
        if ((status == SOCK_CLOSE_WAIT) && (getSn_RX_RSR(sn) == 0) &&
            ((client->state == WS_CLIENT_HANDSHAKE) || (client->state == WS_CLIENT_OPEN) || (client->state == WS_CLIENT_CLOSING))) {
            if (!client->close_received) {
                printf(" Closed by server\n");
            }

            ws_client_disconnect(sn, client);
        }
        break;
    }

    ws_client_check_timeout(sn, client);
}

/* Connection */
static void ws_client_reset(ws_client_t *client, uint32_t reconnect_delay_ms) {
    client->state = WS_CLIENT_IDLE;
    client->rx_len = 0;
    client->key[0] = '\0';
    client->frag_active = false;
    client->tx_started = false;
    client->close_sent = false;
    client->close_received = false;
    client->send_count = 0;
    client->send_ms = 0;
    client->state_ms = ws_millis();
    client->reconnect_delay_ms = reconnect_delay_ms;

    if (reconnect_delay_ms > 0) {
        printf(" Reconnect in %d s\n", (int)(reconnect_delay_ms / 1000));
    }
}

static void ws_client_set_state(ws_client_t *client, ws_client_state_t state) {
    client->state = state;
    client->state_ms = ws_millis();
}

static void ws_client_connect(uint8_t sn, ws_client_t *client) {
    /* A random local port, so that a reconnect after reset does not reuse the port of an old connection */
    uint16_t local_port = PORT_LOCAL_BASE + (uint16_t)(get_rand_32() % PORT_LOCAL_RANGE);
    int8_t retval;

    printf(" Connecting to %d.%d.%d.%d : %d\n",
           g_ws_server_ip[0], g_ws_server_ip[1], g_ws_server_ip[2], g_ws_server_ip[3], PORT_WEBSOCKET_SERVER);

    if ((retval = socket(sn, Sn_MR_TCP, local_port, SF_TCP_NODELAY)) != sn) {
        printf(" socket error : %d\n", retval);

        ws_client_reset(client, WS_RECONNECT_DELAY_MS);

        return;
    }

    /*
        Same command as connect(), but does not wait for SOCK_ESTABLISHED.
        connect() of ioLibrary blocks until the connection is established or the chip's retransmission
        timeout expires. ws_client_check_timeout() limits the wait to WS_CONNECT_TIMEOUT_MS.
    */
    setSn_DIPR(sn, g_ws_server_ip);
    setSn_DPORT(sn, PORT_WEBSOCKET_SERVER);
    setSn_CR(sn, Sn_CR_CONNECT);

    while (getSn_CR(sn))
        ;

    ws_client_set_state(client, WS_CLIENT_CONNECTING);
}

static int32_t ws_client_recv(uint8_t sn, ws_client_t *client) {
    uint16_t size = (uint16_t)getSn_RX_RSR(sn);
    uint16_t space = WS_RX_BUF_SIZE - client->rx_len;
    int32_t retval;

    /* recv() blocks while the RX buffer is empty, so call it only when data is waiting */
    if ((size == 0) || (space == 0)) {
        return 0;
    }

    if (size > space) {
        size = space;
    }

    if ((retval = recv(sn, client->rx_buf + client->rx_len, size)) <= 0) {
        return retval;
    }

    client->rx_len += (uint16_t)retval;

    return retval;
}

static void ws_client_consume(ws_client_t *client, uint16_t len) {
    if (len >= client->rx_len) {
        client->rx_len = 0;

        return;
    }

    memmove(client->rx_buf, client->rx_buf + len, client->rx_len - len);
    client->rx_len -= len;
}

static void ws_client_disconnect(uint8_t sn, ws_client_t *client) {
    /*
        Same command as disconnect(), but does not wait for SOCK_CLOSED.
        ws_client_check_timeout() closes the socket if the FIN handshake does not finish.
    */
    setSn_CR(sn, Sn_CR_DISCON);

    while (getSn_CR(sn))
        ;

    client->rx_len = 0;
    ws_client_set_state(client, WS_CLIENT_DISCONNECT);
}

static void ws_client_drain(uint8_t sn) {
    uint16_t size = (uint16_t)getSn_RX_RSR(sn);

    /*
        Discard data the server is still sending after our FIN, so that its FIN can follow.
        recv() cannot be used here because it closes the socket in states other than ESTABLISHED / CLOSE_WAIT.
    */
    if (size > 0) {
        wiz_recv_ignore(sn, size);
        setSn_CR(sn, Sn_CR_RECV);

        while (getSn_CR(sn))
            ;
    }
}

static void ws_client_abort(uint8_t sn, ws_client_t *client, const char *reason) {
    printf(" %s, socket closed\n", reason);

    close(sn);
    ws_client_reset(client, WS_RECONNECT_DELAY_MS);
}

static void ws_client_check_timeout(uint8_t sn, ws_client_t *client) {
    uint32_t elapsed = ws_millis() - client->state_ms;

    switch (client->state) {
    case WS_CLIENT_CONNECTING:
        if (elapsed >= WS_CONNECT_TIMEOUT_MS) {
            ws_client_abort(sn, client, "Connect timeout");
        }
        break;

    case WS_CLIENT_HANDSHAKE:
        if (elapsed >= WS_HANDSHAKE_TIMEOUT_MS) {
            printf(" Handshake timeout\n");

            ws_client_disconnect(sn, client);
        }
        break;

    case WS_CLIENT_CLOSING:
        /* The server did not answer the Close frame, or did not close the TCP connection */
        if (elapsed >= WS_CLOSE_TIMEOUT_MS) {
            printf(" Close timeout\n");

            ws_client_disconnect(sn, client);
        }
        break;

    case WS_CLIENT_DISCONNECT:
        /* close() releases the socket without sending FIN, so it is used only as the last step */
        if (elapsed >= WS_DISCONNECT_TIMEOUT_MS) {
            ws_client_abort(sn, client, "Disconnect timeout");
        }
        break;

    default:
        break;
    }
}

/* Handshake */
static void ws_send_handshake_request(uint8_t sn, ws_client_t *client) {
    rng_128_t random;
    char host[24]; // "255.255.255.255:65535"
    uint16_t len;

    /* A new random Sec-WebSocket-Key for every connection (RFC 6455 section 4.1) */
    get_rand_128(&random);
    ws_make_key((const uint8_t *)random.r, client->key);

    snprintf(host, sizeof(host), "%d.%d.%d.%d:%d",
             g_ws_server_ip[0], g_ws_server_ip[1], g_ws_server_ip[2], g_ws_server_ip[3], PORT_WEBSOCKET_SERVER);

    len = ws_build_handshake_request(host, WS_SERVER_PATH, client->key, g_ws_tx_buf, sizeof(g_ws_tx_buf));

    if (ws_send_all(sn, client, g_ws_tx_buf, len) < 0) {
        ws_client_abort(sn, client, "send error");

        return;
    }

    ws_client_set_state(client, WS_CLIENT_HANDSHAKE);
}

static void ws_process_handshake(uint8_t sn, ws_client_t *client) {
    ws_http_response_t res;

    switch (ws_parse_http_response(client->rx_buf, client->rx_len, client->key, &res)) {
    case WS_RESPONSE_INCOMPLETE:
        if (client->rx_len >= WS_RX_BUF_SIZE) {
            printf(" Handshake failed : response too large\n");

            ws_client_disconnect(sn, client);
        }
        break;

    case WS_RESPONSE_OK:
        printf(" WebSocket open (path %s)\n", WS_SERVER_PATH);

        /* Keep any frame that arrived together with the response */
        ws_client_consume(client, res.header_len);
        ws_client_set_state(client, WS_CLIENT_OPEN);
        break;

    /* The WebSocket connection is not established, so the TCP connection is closed without a Close frame */
    case WS_RESPONSE_BAD_STATUS:
        printf(" Handshake failed : HTTP status %d\n", res.status);

        ws_client_disconnect(sn, client);
        break;

    case WS_RESPONSE_BAD_HEADER:
        printf(" Handshake failed : invalid Upgrade / Connection header, or an extension / subprotocol not requested\n");

        ws_client_disconnect(sn, client);
        break;

    case WS_RESPONSE_BAD_ACCEPT:
    default:
        printf(" Handshake failed : Sec-WebSocket-Accept mismatch\n");

        ws_client_disconnect(sn, client);
        break;
    }
}

/* Frame */
static void ws_process_frames(uint8_t sn, ws_client_t *client) {
    ws_frame_t frame;
    int32_t retval;

    /* After the server's Close frame, the rest of the stream is ignored */
    if (client->close_received) {
        client->rx_len = 0;

        return;
    }

    while ((client->rx_len > 0) && !client->close_received &&
           ((client->state == WS_CLIENT_OPEN) || (client->state == WS_CLIENT_CLOSING))) {
        retval = ws_parse_frame(client->rx_buf, client->rx_len, false, &frame);

        /* Wait for the rest of the frame */
        if (retval == 0) {
            break;
        }

        if (retval < 0) {
            printf(" %s -> Close %ld\n", (-retval == WS_CLOSE_TOO_BIG) ? "Message too big" : "Protocol error", -retval);

            ws_fail_connection(sn, client, (uint16_t)(-retval));
            break;
        }

        /* TX buffer is full, keep the frame and retry on the next loop */
        if (!ws_handle_frame(sn, client, &frame)) {
            break;
        }

        ws_client_consume(client, (uint16_t)retval);
    }
}

static bool ws_handle_frame(uint8_t sn, ws_client_t *client, ws_frame_t *frame) {
    uint16_t code = 0;
    uint16_t recv_code = 0;

    switch (frame->opcode) {
    case WS_OPCODE_TEXT:
    case WS_OPCODE_BINARY:
    case WS_OPCODE_CONT:
        /* Continuation is allowed only inside a fragmented message, Text / Binary only outside */
        if ((frame->opcode == WS_OPCODE_CONT) != client->frag_active) {
            printf(" Unexpected %s frame -> Close %d\n", (frame->opcode == WS_OPCODE_CONT) ? "continuation" : "data",
                   WS_CLOSE_PROTOCOL_ERROR);

            ws_fail_connection(sn, client, WS_CLOSE_PROTOCOL_ERROR);

            return true;
        }

        ws_print_frame("Recv", frame->opcode, frame->fin, frame->payload, frame->payload_len);

        client->frag_active = !frame->fin;
        break;

    case WS_OPCODE_PING:
        /* No frame is sent after our Close frame */
        if (client->close_sent) {
            printf(" Ping %d bytes, ignored after Close\n", frame->payload_len);
            break;
        }

        if (!ws_tx_ready(sn, client, WS_MASKED_FRAME_HEADER_MAX_SIZE + frame->payload_len)) {
            return false;
        }

        printf(" Ping %d bytes -> Pong\n", frame->payload_len);

        if (ws_send_frame(sn, client, true, WS_OPCODE_PONG, frame->payload, frame->payload_len) < 0) {
            ws_client_abort(sn, client, "send error");
        }
        break;

    case WS_OPCODE_PONG:
        printf(" Pong\n");
        break;

    case WS_OPCODE_CLOSE:
        if (frame->payload_len >= 2) {
            recv_code = ((uint16_t)frame->payload[0] << 8) | frame->payload[1];
        }

        if (client->close_sent) {
            /* Answer to our Close frame */
            printf(" Close %d received\n", recv_code);
        } else {
            if (!ws_tx_ready(sn, client, WS_MASKED_FRAME_HEADER_MAX_SIZE + 2)) {
                return false;
            }

            /* Reply with the same status code, or 1002 if it is invalid */
            if (frame->payload_len >= 2) {
                code = ws_is_valid_close_code(recv_code) ? recv_code : WS_CLOSE_PROTOCOL_ERROR;
            } else if (frame->payload_len == 1) {
                code = WS_CLOSE_PROTOCOL_ERROR;
            }

            printf(" Close %d received -> Close %d\n", recv_code, code);

            if (ws_send_close_frame(sn, client, code) < 0) {
                ws_client_abort(sn, client, "send error");

                return true;
            }

            client->close_sent = true;
            ws_client_set_state(client, WS_CLIENT_CLOSING);
        }

        /* The server closes the TCP connection first (RFC 6455 section 7.1.1) */
        client->close_received = true;
        break;

    default:
        break;
    }

    return true;
}

static void ws_fail_connection(uint8_t sn, ws_client_t *client, uint16_t code) {
    /*
        RFC 6455 section 7.1.7 : send a Close frame, then close the TCP connection
        without waiting for the server's Close frame. The rest of the stream is not parsed.
        If the Close frame cannot be queued, only FIN is sent.
    */
    if (!client->close_sent && ws_tx_ready(sn, client, WS_MASKED_FRAME_HEADER_MAX_SIZE + 2) &&
        (ws_send_close_frame(sn, client, code) < 0)) {
        ws_client_abort(sn, client, "send error");

        return;
    }

    ws_client_disconnect(sn, client);
}

static void ws_send_message(uint8_t sn, ws_client_t *client) {
    char message[WS_MESSAGE_MAX_LEN];
    int len;

    /* The first message is sent right after the handshake */
    if ((client->send_count > 0) && (ws_millis() - client->send_ms < WS_SEND_INTERVAL_MS)) {
        return;
    }

#if WS_SEND_COUNT > 0
    if (client->send_count >= WS_SEND_COUNT) {
        if (!ws_tx_ready(sn, client, WS_MASKED_FRAME_HEADER_MAX_SIZE + 2)) {
            return;
        }

        printf(" %d messages sent -> Close %d\n", WS_SEND_COUNT, WS_CLOSE_NORMAL);

        if (ws_send_close_frame(sn, client, WS_CLOSE_NORMAL) < 0) {
            ws_client_abort(sn, client, "send error");

            return;
        }

        client->close_sent = true;
        ws_client_set_state(client, WS_CLIENT_CLOSING);

        return;
    }
#endif

    len = snprintf(message, sizeof(message), "Hello, WIZnet! #%lu", (unsigned long)(client->send_count + 1));

    /* The server is not reading, try again on the next loop */
    if (!ws_tx_ready(sn, client, WS_MASKED_FRAME_HEADER_MAX_SIZE + len)) {
        return;
    }

    ws_print_frame("Send", WS_OPCODE_TEXT, true, (const uint8_t *)message, (uint16_t)len);

    if (ws_send_frame(sn, client, true, WS_OPCODE_TEXT, (const uint8_t *)message, (uint16_t)len) < 0) {
        ws_client_abort(sn, client, "send error");

        return;
    }

    client->send_count++;
    client->send_ms = ws_millis();
}

/* Send */
static bool ws_tx_ready(uint8_t sn, ws_client_t *client, uint16_t len) {
    /*
        send() of ioLibrary waits until the previous SEND command completes and the TX buffer has room.
        Check both first so that a server that stops reading cannot stall the main loop.
    */
    if (client->tx_started && !(getSn_IR(sn) & Sn_IR_SENDOK)) {
        return false;
    }

    return (uint16_t)getSn_TX_FSR(sn) >= len;
}

static int32_t ws_send_frame(uint8_t sn, ws_client_t *client, bool fin, uint8_t opcode, const uint8_t *payload, uint16_t len) {
    uint32_t random = get_rand_32();
    uint8_t mask[4];
    uint16_t frame_len;

    /* Client frames are masked with a new random key for every frame (RFC 6455 section 5.3) */
    memcpy(mask, &random, sizeof(mask));

    frame_len = ws_build_masked_frame(g_ws_tx_buf, fin, opcode, payload, len, mask);

    return ws_send_all(sn, client, g_ws_tx_buf, frame_len);
}

static int32_t ws_send_close_frame(uint8_t sn, ws_client_t *client, uint16_t code) {
    uint8_t payload[2];

    /* code 0 : Close frame without status code */
    payload[0] = (uint8_t)(code >> 8);
    payload[1] = (uint8_t)(code & 0xFF);

    return ws_send_frame(sn, client, true, WS_OPCODE_CLOSE, payload, (code != 0) ? 2 : 0);
}

static int32_t ws_send_all(uint8_t sn, ws_client_t *client, const uint8_t *buf, uint16_t len) {
    uint16_t sent = 0;
    int32_t retval;

    while (sent < len) {
        if ((retval = send(sn, (uint8_t *)buf + sent, len - sent)) < 0) {
            return retval;
        }

        sent += (uint16_t)retval; // SOCK_BUSY (0) : retry
    }

    client->tx_started = true;

    return sent;
}

/* Utility */
static uint32_t ws_millis(void) {
    return to_ms_since_boot(get_absolute_time());
}

static void ws_print_frame(const char *direction, uint8_t opcode, bool fin, const uint8_t *payload, uint16_t len) {
    const char *type;
    uint16_t text_len;

    if (opcode == WS_OPCODE_TEXT) {
        type = "Text";
    } else if (opcode == WS_OPCODE_BINARY) {
        type = "Binary";
    } else {
        type = "Continuation";
    }

    printf(" %s %s%s %d bytes", direction, type, fin ? "" : " (FIN=0)", len);

    /* Print the beginning of text messages only, printing every byte slows down the loop */
    if (opcode == WS_OPCODE_TEXT) {
        text_len = (len > WS_LOG_TEXT_MAX_LEN) ? WS_LOG_TEXT_MAX_LEN : len;

        printf(" : %.*s%s", text_len, (const char *)payload, (len > text_len) ? "..." : "");
    }

    printf("\n");
}
