/**
 * Pico-to-Pico Ethernet test, symmetric / full duplex (no PC on the network needed).
 *
 * Built twice from this one file (targets pico_to_pico_a / pico_to_pico_b); same logic on both:
 *   pico_to_pico_a.uf2 : IP 192.168.11.2, talks to 192.168.11.3
 *   pico_to_pico_b.uf2 : IP 192.168.11.3, talks to 192.168.11.2
 *
 * Each board sends "from A #N" (or B) to the other every SEND_INTERVAL_MS and, at the
 * same time, receives whatever the other board sends. Neither waits for the other.
 *
 * Onboard LED (works without a serial monitor):
 *   solid ON           -> stuck in startup: no Ethernet link (cable / other board off)
 *                         or the W5100S was not detected (check HAT seating)
 *   one short flash/s  -> WORKING: packets from the other board arrived in the last second
 *   off                -> link is up but nothing is arriving from the other board
 *
 * Serial (USB, 115200) prints once a second: packets sent, packets received, last message.
 */

#include <stdio.h>
#include <string.h>

#include "port_common.h"

#include "wizchip_conf.h"
#include "wizchip_spi.h"
#include "socket.h"

#define SOCKET_UDP 0
#define UDP_PORT 5000
#define BUF_SIZE 64
#define SEND_INTERVAL_MS 100 /* 10 packets/s each way */
#define REPORT_INTERVAL_MS 1000
#define FLASH_MS 100

#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 25
#endif
#define LED_PIN PICO_DEFAULT_LED_PIN

#if defined(BOARD_A)
#define MY_LAST_OCTET 2
#define PEER_LAST_OCTET 3
#define BOARD_LETTER "A"
#elif defined(BOARD_B)
#define MY_LAST_OCTET 3
#define PEER_LAST_OCTET 2
#define BOARD_LETTER "B"
#else
#error "Define BOARD_A or BOARD_B"
#endif

static wiz_NetInfo g_net_info = {
    .mac = {0x00, 0x08, 0xDC, 0x12, 0x34, MY_LAST_OCTET}, // must differ between the two boards
    .ip = {192, 168, 11, MY_LAST_OCTET},
    .sn = {255, 255, 255, 0},
    .gw = {192, 168, 11, 1},
    .dns = {8, 8, 8, 8},
    .dhcp = NETINFO_STATIC,
};

static uint8_t g_peer_ip[4] = {192, 168, 11, PEER_LAST_OCTET};
static uint8_t g_tx_buf[BUF_SIZE];
static uint8_t g_rx_buf[BUF_SIZE + 1];
static char g_last_rx[BUF_SIZE + 1] = "(nothing yet)";

static absolute_time_t g_led_off_at;

static void led_flash(void) {
    gpio_put(LED_PIN, 1);
    g_led_off_at = make_timeout_time_ms(FLASH_MS);
}

static void led_update(void) {
    if (time_reached(g_led_off_at)) {
        gpio_put(LED_PIN, 0);
    }
}

int main() {
    stdio_init_all();

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    gpio_put(LED_PIN, 1); /* solid on until the network is up */

    sleep_ms(3000); /* time to open the serial monitor */
    printf("\n=== Pico-to-Pico full duplex test: board %s ===\n", BOARD_LETTER);

    wizchip_spi_initialize();
    wizchip_cris_initialize();
    wizchip_reset();
    printf("Waiting for Ethernet link (LED stays on until it comes up)...\n");
    wizchip_initialize(); /* blocks until the cable has a link */
    wizchip_check();      /* blocks if the W5100S does not answer */
    network_initialize(g_net_info);
    print_network_information(g_net_info);

    if (socket(SOCKET_UDP, Sn_MR_UDP, UDP_PORT, 0) != SOCKET_UDP) {
        printf("socket() failed\n");
        while (1) {
            tight_loop_contents();
        }
    }
    printf("UDP port %d open, peer is %d.%d.%d.%d\n", UDP_PORT,
           g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3]);

    gpio_put(LED_PIN, 0);
    g_led_off_at = get_absolute_time();

    uint32_t sent = 0, send_errors = 0, received = 0, received_this_period = 0;
    absolute_time_t next_send = get_absolute_time();
    absolute_time_t next_report = make_timeout_time_ms(REPORT_INTERVAL_MS);
    uint8_t from_ip[4];
    uint16_t from_port;

    while (1) {
        led_update();

        /* --- Transmit: on a timer, independent of anything we receive --- */
        if (time_reached(next_send)) {
            next_send = make_timeout_time_ms(SEND_INTERVAL_MS);
            int n = snprintf((char *)g_tx_buf, sizeof(g_tx_buf), "from %s #%lu",
                             BOARD_LETTER, (unsigned long)sent);
            /* The first send can take a moment while the chip resolves the peer's MAC (ARP). */
            if (sendto(SOCKET_UDP, g_tx_buf, n, g_peer_ip, UDP_PORT) < 0) {
                send_errors++;
            }
            sent++;
        }

        /* --- Receive: drain everything that has arrived --- */
        while (getSn_RX_RSR(SOCKET_UDP) > 0) {
            int32_t len = recvfrom(SOCKET_UDP, g_rx_buf, BUF_SIZE, from_ip, &from_port);
            if (len <= 0) {
                break;
            }
            g_rx_buf[len] = '\0';
            memcpy(g_last_rx, g_rx_buf, len + 1);
            received++;
            received_this_period++;
        }

        /* --- Once a second: report and blink if the other board is talking --- */
        if (time_reached(next_report)) {
            next_report = make_timeout_time_ms(REPORT_INTERVAL_MS);
            printf("[%s] sent %lu (errors %lu) | received %lu (+%lu this second) | last: \"%s\"\n",
                   BOARD_LETTER, (unsigned long)sent, (unsigned long)send_errors,
                   (unsigned long)received, (unsigned long)received_this_period, g_last_rx);
            if (received_this_period > 0) {
                led_flash();
            }
            received_this_period = 0;
        }
    }
}
