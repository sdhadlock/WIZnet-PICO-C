/**
    Copyright (c) 2026 WIZnet Co.,Ltd

    SPDX-License-Identifier: BSD-3-Clause
*/

/**
    ----------------------------------------------------------------------------------------------------
    Includes
    ----------------------------------------------------------------------------------------------------
*/
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "websocket.h"

/**
    ----------------------------------------------------------------------------------------------------
    Macros
    ----------------------------------------------------------------------------------------------------
*/
/* Handshake */
#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
#define WS_GUID_LEN 36

/* SHA-1 */
#define WS_SHA1_DIGEST_SIZE 20
#define WS_SHA1_BLOCK_SIZE 64

/**
    ----------------------------------------------------------------------------------------------------
    Variables
    ----------------------------------------------------------------------------------------------------
*/
static const char g_base64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/**
    ----------------------------------------------------------------------------------------------------
    Functions
    ----------------------------------------------------------------------------------------------------
*/
/* SHA-1 (FIPS 180-4) */
static uint32_t ws_rol32(uint32_t value, uint8_t bits);
static void ws_sha1_block(uint32_t state[5], const uint8_t *block);
static void ws_sha1(const uint8_t *data, uint32_t len, uint8_t *digest);

/* Base64 (RFC 4648) */
static uint16_t ws_base64_encode(const uint8_t *in, uint16_t len, char *out);

/* String */
static const char *ws_find(const char *buf, uint16_t len, const char *pattern);
static bool ws_equal_nocase(const char *str, uint16_t len, const char *ref);
static void ws_trim(const char **str, uint16_t *len);
static bool ws_has_token(const char *value, uint16_t len, const char *token);

/* Handshake */
ws_http_result_t ws_parse_http_request(uint8_t *buf, uint16_t len, ws_http_request_t *req) {
    const char *start = (const char *)buf;
    const char *end;
    const char *line;
    const char *line_end;
    const char *sp1;
    const char *sp2;
    const char *colon;
    const char *value;
    uint16_t value_len;
    uint16_t path_len;
    bool has_upgrade = false;
    bool upgrade_ok = false;
    bool connection_ok = false;
    bool key_ok = false;
    bool has_version = false;
    bool version_ok = false;

    buf[len] = '\0';

    /* Wait until the whole header is received */
    if ((end = ws_find(start, len, "\r\n\r\n")) == NULL) {
        return WS_HTTP_INCOMPLETE;
    }

    memset(req, 0, sizeof(ws_http_request_t));
    req->header_len = (uint16_t)(end - start) + 4;

    /* Request line : GET <path> HTTP/1.1 */
    line_end = ws_find(start, (uint16_t)(end + 2 - start), "\r\n");
    sp1 = memchr(start, ' ', line_end - start);

    if ((sp1 == NULL) || (sp1 - start != 3) || (memcmp(start, "GET", 3) != 0)) {
        return WS_HTTP_BAD_REQUEST;
    }

    sp2 = memchr(sp1 + 1, ' ', line_end - (sp1 + 1));

    if ((sp2 == NULL) || (sp2 == sp1 + 1) || (line_end - (sp2 + 1) != 8) || (memcmp(sp2 + 1, "HTTP/1.1", 8) != 0)) {
        return WS_HTTP_BAD_REQUEST;
    }

    path_len = (uint16_t)(sp2 - (sp1 + 1));

    if (path_len > WS_PATH_MAX_LEN - 1) {
        path_len = WS_PATH_MAX_LEN - 1;
    }

    memcpy(req->path, sp1 + 1, path_len);

    /* Header fields, names are case-insensitive */
    for (line = line_end + 2; line < end + 2; line = line_end + 2) {
        line_end = ws_find(line, (uint16_t)(end + 2 - line), "\r\n");

        if ((colon = memchr(line, ':', line_end - line)) == NULL) {
            continue;
        }

        value = colon + 1;
        value_len = (uint16_t)(line_end - value);
        ws_trim(&value, &value_len);

        if (ws_equal_nocase(line, (uint16_t)(colon - line), "Upgrade")) {
            has_upgrade = true;
            upgrade_ok |= ws_has_token(value, value_len, "websocket");
        } else if (ws_equal_nocase(line, (uint16_t)(colon - line), "Connection")) {
            /* Firefox sends "Connection: keep-alive, Upgrade" */
            connection_ok |= ws_has_token(value, value_len, "Upgrade");
        } else if (ws_equal_nocase(line, (uint16_t)(colon - line), "Sec-WebSocket-Key")) {
            if (value_len == WS_KEY_LEN) {
                memcpy(req->key, value, WS_KEY_LEN);
                req->key[WS_KEY_LEN] = '\0';
                key_ok = true;
            }
        } else if (ws_equal_nocase(line, (uint16_t)(colon - line), "Sec-WebSocket-Version")) {
            has_version = true;
            version_ok = ws_equal_nocase(value, value_len, WS_VERSION);
        }
    }

    if (!has_upgrade) {
        return WS_HTTP_GET;
    }

    if (!upgrade_ok || !connection_ok || !key_ok || !has_version) {
        return WS_HTTP_BAD_REQUEST;
    }

    if (!version_ok) {
        return WS_HTTP_BAD_VERSION;
    }

    return WS_HTTP_UPGRADE;
}

void ws_make_accept_key(const char *key, char *accept) {
    uint8_t buf[WS_KEY_LEN + WS_GUID_LEN];
    uint8_t digest[WS_SHA1_DIGEST_SIZE];

    memcpy(buf, key, WS_KEY_LEN);
    memcpy(buf + WS_KEY_LEN, WS_GUID, WS_GUID_LEN);

    ws_sha1(buf, sizeof(buf), digest);
    ws_base64_encode(digest, WS_SHA1_DIGEST_SIZE, accept);
}

uint16_t ws_build_handshake_response(const char *key, uint8_t *out, uint16_t size) {
    char accept[WS_ACCEPT_LEN + 1];
    int len;

    ws_make_accept_key(key, accept);

    len = snprintf((char *)out, size,
                   "HTTP/1.1 101 Switching Protocols\r\n"
                   "Upgrade: websocket\r\n"
                   "Connection: Upgrade\r\n"
                   "Sec-WebSocket-Accept: %s\r\n"
                   "\r\n",
                   accept);

    if ((len < 0) || (len >= size)) {
        return 0;
    }

    return (uint16_t)len;
}

void ws_make_key(const uint8_t *random, char *key) {
    ws_base64_encode(random, WS_KEY_RANDOM_SIZE, key);
}

uint16_t ws_build_handshake_request(const char *host, const char *path, const char *key, uint8_t *out, uint16_t size) {
    int len;

    len = snprintf((char *)out, size,
                   "GET %s HTTP/1.1\r\n"
                   "Host: %s\r\n"
                   "Upgrade: websocket\r\n"
                   "Connection: Upgrade\r\n"
                   "Sec-WebSocket-Key: %s\r\n"
                   "Sec-WebSocket-Version: " WS_VERSION "\r\n"
                   "\r\n",
                   path, host, key);

    if ((len < 0) || (len >= size)) {
        return 0;
    }

    return (uint16_t)len;
}

ws_http_response_result_t ws_parse_http_response(const uint8_t *buf, uint16_t len, const char *key, ws_http_response_t *res) {
    const char *start = (const char *)buf;
    const char *end;
    const char *line;
    const char *line_end;
    const char *colon;
    const char *value;
    uint16_t value_len;
    char accept[WS_ACCEPT_LEN + 1];
    bool upgrade_ok = false;
    bool connection_ok = false;
    bool accept_ok = false;
    bool extra_ok = true;

    /* Wait until the whole header is received */
    if ((end = ws_find(start, len, "\r\n\r\n")) == NULL) {
        return WS_RESPONSE_INCOMPLETE;
    }

    memset(res, 0, sizeof(ws_http_response_t));
    res->header_len = (uint16_t)(end - start) + 4;

    /* Status line : HTTP/1.1 101 Switching Protocols */
    line_end = ws_find(start, (uint16_t)(end + 2 - start), "\r\n");

    if ((line_end - start >= 12) && (memcmp(start, "HTTP/1.", 7) == 0) && isdigit((unsigned char)start[7]) &&
        (start[8] == ' ') && isdigit((unsigned char)start[9]) && isdigit((unsigned char)start[10]) &&
        isdigit((unsigned char)start[11]) && ((line_end - start == 12) || (start[12] == ' '))) {
        res->status = (uint16_t)((start[9] - '0') * 100 + (start[10] - '0') * 10 + (start[11] - '0'));
    }

    if ((res->status != 101) || (memcmp(start, "HTTP/1.1", 8) != 0)) {
        return WS_RESPONSE_BAD_STATUS;
    }

    ws_make_accept_key(key, accept);

    /* Header fields, names are case-insensitive */
    for (line = line_end + 2; line < end + 2; line = line_end + 2) {
        line_end = ws_find(line, (uint16_t)(end + 2 - line), "\r\n");

        if ((colon = memchr(line, ':', line_end - line)) == NULL) {
            continue;
        }

        value = colon + 1;
        value_len = (uint16_t)(line_end - value);
        ws_trim(&value, &value_len);

        if (ws_equal_nocase(line, (uint16_t)(colon - line), "Upgrade")) {
            upgrade_ok |= ws_equal_nocase(value, value_len, "websocket");
        } else if (ws_equal_nocase(line, (uint16_t)(colon - line), "Connection")) {
            connection_ok |= ws_has_token(value, value_len, "Upgrade");
        } else if (ws_equal_nocase(line, (uint16_t)(colon - line), "Sec-WebSocket-Accept")) {
            accept_ok = (value_len == WS_ACCEPT_LEN) && (memcmp(value, accept, WS_ACCEPT_LEN) == 0);
        } else if (ws_equal_nocase(line, (uint16_t)(colon - line), "Sec-WebSocket-Extensions") ||
                   ws_equal_nocase(line, (uint16_t)(colon - line), "Sec-WebSocket-Protocol")) {
            /* The request offers neither, so the server must not select one */
            if (value_len > 0) {
                extra_ok = false;
            }
        }
    }

    if (!upgrade_ok || !connection_ok || !extra_ok) {
        return WS_RESPONSE_BAD_HEADER;
    }

    if (!accept_ok) {
        return WS_RESPONSE_BAD_ACCEPT;
    }

    return WS_RESPONSE_OK;
}

/* Frame */
int32_t ws_parse_frame(uint8_t *buf, uint16_t len, bool masked, ws_frame_t *frame) {
    uint8_t opcode;
    uint16_t header_len = 2;
    uint64_t payload_len;
    uint8_t i;

    if (len < 2) {
        return 0;
    }

    opcode = buf[0] & 0x0F;

    /* No extension is negotiated, so RSV1-3 must be 0 */
    if (buf[0] & 0x70) {
        return -WS_CLOSE_PROTOCOL_ERROR;
    }

    if ((opcode > WS_OPCODE_BINARY && opcode < WS_OPCODE_CLOSE) || (opcode > WS_OPCODE_PONG)) {
        return -WS_CLOSE_PROTOCOL_ERROR;
    }

    /* Client to server frames must be masked, server to client frames must not (RFC 6455 section 5.1) */
    if (((buf[1] & 0x80) != 0) != masked) {
        return -WS_CLOSE_PROTOCOL_ERROR;
    }

    payload_len = buf[1] & 0x7F;

    /* Control frames must not be fragmented and carry at most 125 bytes */
    if ((opcode >= WS_OPCODE_CLOSE) && (!(buf[0] & 0x80) || (payload_len > 125))) {
        return -WS_CLOSE_PROTOCOL_ERROR;
    }

    if (payload_len == 126) {
        if (len < 4) {
            return 0;
        }

        payload_len = ((uint16_t)buf[2] << 8) | buf[3];
        header_len = 4;
    } else if (payload_len == 127) {
        if (len < 10) {
            return 0;
        }

        /* The most significant bit must be 0 */
        if (buf[2] & 0x80) {
            return -WS_CLOSE_PROTOCOL_ERROR;
        }

        payload_len = 0;

        for (i = 0; i < 8; i++) {
            payload_len = (payload_len << 8) | buf[2 + i];
        }

        header_len = 10;
    }

    if (masked) {
        header_len += 4; // Masking key
    }

    /*
        Reject before the payload arrives. The whole frame must fit in the receive buffer,
        otherwise a frame with a non-minimal 64-bit length would never be completed.
    */
    if ((payload_len > WS_PAYLOAD_MAX_SIZE) || (header_len + payload_len > WS_RX_BUF_SIZE)) {
        return -WS_CLOSE_TOO_BIG;
    }

    if (len < header_len + payload_len) {
        return 0;
    }

    frame->fin = (buf[0] & 0x80) ? true : false;
    frame->opcode = opcode;

    if (masked) {
        memcpy(frame->mask, buf + header_len - 4, 4);
    } else {
        memset(frame->mask, 0, 4);
    }

    frame->payload = buf + header_len;
    frame->payload_len = (uint16_t)payload_len;

    return (int32_t)(header_len + payload_len);
}

void ws_unmask_payload(ws_frame_t *frame) {
    uint16_t i;

    for (i = 0; i < frame->payload_len; i++) {
        frame->payload[i] ^= frame->mask[i & 0x03];
    }
}

uint16_t ws_build_frame_header(uint8_t *out, bool fin, uint8_t opcode, uint16_t payload_len) {
    out[0] = (fin ? 0x80 : 0x00) | (opcode & 0x0F);

    if (payload_len <= 125) {
        out[1] = (uint8_t)payload_len;

        return 2;
    }

    out[1] = 126;
    out[2] = (uint8_t)(payload_len >> 8);
    out[3] = (uint8_t)(payload_len & 0xFF);

    return 4;
}

uint16_t ws_build_masked_frame(uint8_t *out, bool fin, uint8_t opcode, const uint8_t *payload, uint16_t payload_len,
                               const uint8_t *mask) {
    uint16_t header_len;
    uint16_t i;

    header_len = ws_build_frame_header(out, fin, opcode, payload_len);
    out[1] |= 0x80; // MASK bit

    memcpy(out + header_len, mask, 4);
    header_len += 4;

    for (i = 0; i < payload_len; i++) {
        out[header_len + i] = payload[i] ^ mask[i & 0x03];
    }

    return header_len + payload_len;
}

bool ws_is_valid_close_code(uint16_t code) {
    /* 1004, 1005, 1006 and 1015 are reserved and must not be sent in a Close frame */
    return ((code >= 1000) && (code <= 1003)) ||
           ((code >= 1007) && (code <= 1011)) ||
           ((code >= 3000) && (code <= 4999));
}

/* SHA-1 */
static uint32_t ws_rol32(uint32_t value, uint8_t bits) {
    return (value << bits) | (value >> (32 - bits));
}

static void ws_sha1_block(uint32_t state[5], const uint8_t *block) {
    uint32_t w[16];
    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f;
    uint32_t k;
    uint32_t temp;
    uint8_t i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }

    for (i = 0; i < 80; i++) {
        /* Message schedule kept in a 16-word ring buffer */
        if (i >= 16) {
            w[i & 0x0F] = ws_rol32(w[(i + 13) & 0x0F] ^ w[(i + 8) & 0x0F] ^ w[(i + 2) & 0x0F] ^ w[i & 0x0F], 1);
        }

        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDC;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6;
        }

        temp = ws_rol32(a, 5) + f + e + k + w[i & 0x0F];
        e = d;
        d = c;
        c = ws_rol32(b, 30);
        b = a;
        a = temp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

static void ws_sha1(const uint8_t *data, uint32_t len, uint8_t *digest) {
    uint32_t state[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    uint8_t block[WS_SHA1_BLOCK_SIZE];
    uint64_t bit_len = (uint64_t)len * 8;
    uint8_t i;

    while (len >= WS_SHA1_BLOCK_SIZE) {
        ws_sha1_block(state, data);
        data += WS_SHA1_BLOCK_SIZE;
        len -= WS_SHA1_BLOCK_SIZE;
    }

    /* Padding : 0x80, zeros, 64-bit big-endian message length in bits */
    memset(block, 0, sizeof(block));
    memcpy(block, data, len);
    block[len] = 0x80;

    if (len >= WS_SHA1_BLOCK_SIZE - 8) {
        ws_sha1_block(state, block);
        memset(block, 0, sizeof(block));
    }

    for (i = 0; i < 8; i++) {
        block[WS_SHA1_BLOCK_SIZE - 1 - i] = (uint8_t)(bit_len >> (i * 8));
    }

    ws_sha1_block(state, block);

    for (i = 0; i < WS_SHA1_DIGEST_SIZE; i++) {
        digest[i] = (uint8_t)(state[i >> 2] >> ((3 - (i & 0x03)) * 8));
    }
}

/* Base64 */
static uint16_t ws_base64_encode(const uint8_t *in, uint16_t len, char *out) {
    uint16_t i;
    uint16_t o = 0;

    for (i = 0; i + 2 < len; i += 3) {
        out[o++] = g_base64_table[in[i] >> 2];
        out[o++] = g_base64_table[((in[i] & 0x03) << 4) | (in[i + 1] >> 4)];
        out[o++] = g_base64_table[((in[i + 1] & 0x0F) << 2) | (in[i + 2] >> 6)];
        out[o++] = g_base64_table[in[i + 2] & 0x3F];
    }

    if (i < len) {
        out[o++] = g_base64_table[in[i] >> 2];

        if (i + 1 < len) {
            out[o++] = g_base64_table[((in[i] & 0x03) << 4) | (in[i + 1] >> 4)];
            out[o++] = g_base64_table[(in[i + 1] & 0x0F) << 2];
        } else {
            out[o++] = g_base64_table[(in[i] & 0x03) << 4];
            out[o++] = '=';
        }

        out[o++] = '=';
    }

    out[o] = '\0';

    return o;
}

/* String */
static const char *ws_find(const char *buf, uint16_t len, const char *pattern) {
    uint16_t pattern_len = (uint16_t)strlen(pattern);
    uint16_t i;

    if (len < pattern_len) {
        return NULL;
    }

    for (i = 0; i <= len - pattern_len; i++) {
        if (memcmp(buf + i, pattern, pattern_len) == 0) {
            return buf + i;
        }
    }

    return NULL;
}

static bool ws_equal_nocase(const char *str, uint16_t len, const char *ref) {
    uint16_t i;

    if (len != strlen(ref)) {
        return false;
    }

    for (i = 0; i < len; i++) {
        if (tolower((unsigned char)str[i]) != tolower((unsigned char)ref[i])) {
            return false;
        }
    }

    return true;
}

static void ws_trim(const char **str, uint16_t *len) {
    while ((*len > 0) && ((**str == ' ') || (**str == '\t'))) {
        (*str)++;
        (*len)--;
    }

    while ((*len > 0) && (((*str)[*len - 1] == ' ') || ((*str)[*len - 1] == '\t'))) {
        (*len)--;
    }
}

static bool ws_has_token(const char *value, uint16_t len, const char *token) {
    const char *item;
    uint16_t item_len;

    /* Comma separated list, e.g. "keep-alive, Upgrade" */
    while (len > 0) {
        item = value;
        item_len = 0;

        while ((item_len < len) && (value[item_len] != ',')) {
            item_len++;
        }

        value += item_len;
        len -= item_len;

        if (len > 0) {
            value++; // Skip ','
            len--;
        }

        ws_trim(&item, &item_len);

        if (ws_equal_nocase(item, item_len, token)) {
            return true;
        }
    }

    return false;
}
