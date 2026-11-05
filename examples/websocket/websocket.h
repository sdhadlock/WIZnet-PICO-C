/**
    Copyright (c) 2026 WIZnet Co.,Ltd

    SPDX-License-Identifier: BSD-3-Clause
*/

#ifndef _WEBSOCKET_H_
#define _WEBSOCKET_H_

/**
    ----------------------------------------------------------------------------------------------------
    Includes
    ----------------------------------------------------------------------------------------------------
*/
#include <stdbool.h>
#include <stdint.h>

/**
    ----------------------------------------------------------------------------------------------------
    Macros
    ----------------------------------------------------------------------------------------------------
*/
/* Buffer */
#define WS_RX_BUF_SIZE (1024 * 2)
#define WS_PAYLOAD_MAX_SIZE (WS_RX_BUF_SIZE - 8) // Masked client frame with 16-bit extended length
#define WS_FRAME_HEADER_MAX_SIZE 4               // Unmasked server frame, payload up to 65535 bytes
#define WS_MASKED_FRAME_HEADER_MAX_SIZE 8        // Masked client frame, payload up to 65535 bytes

/* Handshake */
#define WS_KEY_RANDOM_SIZE 16 // Random bytes of Sec-WebSocket-Key
#define WS_KEY_LEN 24         // Base64 of 16 random bytes
#define WS_ACCEPT_LEN 28 // Base64 of SHA-1 digest (20 bytes)
#define WS_PATH_MAX_LEN 32
#define WS_VERSION "13"

/* Opcode */
#define WS_OPCODE_CONT 0x0
#define WS_OPCODE_TEXT 0x1
#define WS_OPCODE_BINARY 0x2
#define WS_OPCODE_CLOSE 0x8
#define WS_OPCODE_PING 0x9
#define WS_OPCODE_PONG 0xA

/* Close code */
#define WS_CLOSE_NORMAL 1000
#define WS_CLOSE_PROTOCOL_ERROR 1002
#define WS_CLOSE_TOO_BIG 1009

/**
    ----------------------------------------------------------------------------------------------------
    Variables
    ----------------------------------------------------------------------------------------------------
*/
typedef enum {
    WS_HTTP_INCOMPLETE = 0, // "\r\n\r\n" not received yet
    WS_HTTP_UPGRADE,        // Valid WebSocket upgrade request
    WS_HTTP_GET,            // Plain GET request without Upgrade header
    WS_HTTP_BAD_REQUEST,    // 400 Bad Request
    WS_HTTP_BAD_VERSION     // 426 Upgrade Required
} ws_http_result_t;

typedef struct {
    char path[WS_PATH_MAX_LEN];
    char key[WS_KEY_LEN + 1];
    uint16_t header_len; // Bytes up to and including "\r\n\r\n"
} ws_http_request_t;

typedef enum {
    WS_RESPONSE_INCOMPLETE = 0, // "\r\n\r\n" not received yet
    WS_RESPONSE_OK,             // 101 Switching Protocols with valid headers
    WS_RESPONSE_BAD_STATUS,     // Status code is not 101
    WS_RESPONSE_BAD_HEADER,     // Upgrade / Connection is wrong, or an extension / subprotocol was not requested
    WS_RESPONSE_BAD_ACCEPT      // Sec-WebSocket-Accept is missing or wrong
} ws_http_response_result_t;

typedef struct {
    uint16_t status;     // HTTP status code, 0 if the status line is invalid
    uint16_t header_len; // Bytes up to and including "\r\n\r\n"
} ws_http_response_t;

typedef struct {
    bool fin;
    uint8_t opcode;
    uint8_t mask[4];
    uint8_t *payload; // Points into the receive buffer, still masked until ws_unmask_payload()
    uint16_t payload_len;
} ws_frame_t;

/**
    ----------------------------------------------------------------------------------------------------
    Functions
    ----------------------------------------------------------------------------------------------------
*/
/*! \brief Parse an HTTP request (RFC 6455 section 4.2.1)
    \param buf Receive buffer. buf[len] must be writable because it is set to '\0'
    \param len Number of received bytes
    \param req Parsed path, key and header length
    \return WS_HTTP_INCOMPLETE until "\r\n\r\n" is received, otherwise the request type
*/
ws_http_result_t ws_parse_http_request(uint8_t *buf, uint16_t len, ws_http_request_t *req);

/*! \brief Make Sec-WebSocket-Accept value = Base64(SHA-1(key + GUID))
    \param key Sec-WebSocket-Key, WS_KEY_LEN characters
    \param accept Output, at least WS_ACCEPT_LEN + 1 bytes
*/
void ws_make_accept_key(const char *key, char *accept);

/*! \brief Build "101 Switching Protocols" response
    \return Response length, 0 if size is too small
*/
uint16_t ws_build_handshake_response(const char *key, uint8_t *out, uint16_t size);

/*! \brief Make Sec-WebSocket-Key = Base64 of WS_KEY_RANDOM_SIZE random bytes
    \param random WS_KEY_RANDOM_SIZE random bytes, a new value for every connection
    \param key Output, at least WS_KEY_LEN + 1 bytes
*/
void ws_make_key(const uint8_t *random, char *key);

/*! \brief Build the client handshake request (RFC 6455 section 4.1)
    \param host Host header value, e.g. "192.168.11.133:8080"
    \return Request length, 0 if size is too small
*/
uint16_t ws_build_handshake_request(const char *host, const char *path, const char *key, uint8_t *out, uint16_t size);

/*! \brief Parse the server handshake response (RFC 6455 section 4.1)
    \param key Sec-WebSocket-Key sent in the request
    \param res Status code and header length
    \return WS_RESPONSE_INCOMPLETE until "\r\n\r\n" is received, otherwise the check result
*/
ws_http_response_result_t ws_parse_http_response(const uint8_t *buf, uint16_t len, const char *key, ws_http_response_t *res);

/*! \brief Parse one frame at the start of buf. The payload is not unmasked.
    \param masked true : client frame received by the server, must be masked.
                  false : server frame received by the client, must not be masked
    \return Frame length (> 0), 0 if more data is needed, or -(close code) on protocol error
*/
int32_t ws_parse_frame(uint8_t *buf, uint16_t len, bool masked, ws_frame_t *frame);

/*! \brief Unmask the payload in place. Call once per frame. */
void ws_unmask_payload(ws_frame_t *frame);

/*! \brief Build unmasked server frame header
    \return Header length (2 or 4)
*/
uint16_t ws_build_frame_header(uint8_t *out, bool fin, uint8_t opcode, uint16_t payload_len);

/*! \brief Build a masked client frame : header, masking key and masked payload
    \param out Output, at least WS_MASKED_FRAME_HEADER_MAX_SIZE + payload_len bytes
    \param mask 4-byte masking key, a new random value for every frame
    \return Frame length
*/
uint16_t ws_build_masked_frame(uint8_t *out, bool fin, uint8_t opcode, const uint8_t *payload, uint16_t payload_len,
                               const uint8_t *mask);

/*! \brief Check whether a received close code may be used (RFC 6455 section 7.4) */
bool ws_is_valid_close_code(uint16_t code);

#endif /* _WEBSOCKET_H_ */
