/**
 * Pico-to-Pico Ethernet test (no PC on the network needed).
 *
 * Built twice from this one file:
 *   pico_to_pico_sender.uf2 : IP 192.168.11.2, sends "ping N" to the echo Pico once a second
 *   pico_to_pico_echo.uf2   : IP 192.168.11.3, sends every packet straight back
 *
 * Onboard LED (works without a serial monitor):
 *   solid ON           -> stuck in startup: no Ethernet link (cable / other board off)
 *                         or the W5100S was not detected (check HAT seating)
 *   one short flash/s  -> WORKING: a ping made the round trip (sender) / ping received (echo)
 *   off                -> link is up but no packets are arriving
 *
 * Serial (USB, 115200) prints the same information in more detail.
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
#define PING_INTERVAL_MS 1000
#define FLASH_MS 100

#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 25
#endif
#define LED_PIN PICO_DEFAULT_LED_PIN

#if defined(ROLE_SENDER)
#define MY_LAST_OCTET 2
#define PEER_LAST_OCTET 3
#define ROLE_NAME "SENDER"
#elif defined(ROLE_ECHO)
#define MY_LAST_OCTET 3
#define PEER_LAST_OCTET 2
#define ROLE_NAME "ECHO"
#else
#error "Define ROLE_SENDER or ROLE_ECHO"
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
static uint8_t g_buf[BUF_SIZE + 1];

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

/* Read one waiting packet, if any. Returns its length (0 if none). */
static int32_t udp_receive(uint8_t *from_ip, uint16_t *from_port) {
    uint16_t size = getSn_RX_RSR(SOCKET_UDP);
    if (size == 0) {
        return 0;
    }
    if (size > BUF_SIZE) {
        size = BUF_SIZE;
    }
    int32_t len = recvfrom(SOCKET_UDP, g_buf, size, from_ip, from_port);
    if (len > 0) {
        g_buf[len] = '\0';
    }
    return len;
}

int main() {
    stdio_init_all();

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    gpio_put(LED_PIN, 1); /* solid on until the network is up */

    sleep_ms(3000); /* time to open the serial monitor */
    printf("\n=== Pico-to-Pico test: %s ===\n", ROLE_NAME);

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
    printf("UDP socket open on port %d, peer is %d.%d.%d.%d\n", UDP_PORT,
           g_peer_ip[0], g_peer_ip[1], g_peer_ip[2], g_peer_ip[3]);

    gpio_put(LED_PIN, 0);
    g_led_off_at = get_absolute_time();

    uint8_t from_ip[4];
    uint16_t from_port;

#if defined(ROLE_SENDER)
    uint32_t sent = 0, replies = 0;
    uint32_t sent_at_ms = 0;
    absolute_time_t next_ping = get_absolute_time();

    while (1) {
        led_update();

        if (time_reached(next_ping)) {
            next_ping = make_timeout_time_ms(PING_INTERVAL_MS);
            int n = snprintf((char *)g_buf, sizeof(g_buf), "ping %lu", (unsigned long)sent);
            /* The first sends can be slow while the W5100S resolves the peer's MAC (ARP). */
            int32_t ret = sendto(SOCKET_UDP, g_buf, n, g_peer_ip, UDP_PORT);
            sent_at_ms = to_ms_since_boot(get_absolute_time());
            if (ret < 0) {
                printf("send %lu failed (%ld): echo Pico not answering ARP?\n", (unsigned long)sent, (long)ret);
            }
            sent++;
        }

        int32_t len = udp_receive(from_ip, &from_port);
        if (len > 0) {
            replies++;
            uint32_t rtt = to_ms_since_boot(get_absolute_time()) - sent_at_ms;
            printf("reply \"%s\" from %d.%d.%d.%d  (~%lu ms)  %lu/%lu replies\n", g_buf,
                   from_ip[0], from_ip[1], from_ip[2], from_ip[3],
                   (unsigned long)rtt, (unsigned long)replies, (unsigned long)sent);
            led_flash();
        }
    }
#else /* ROLE_ECHO */
    uint32_t echoed = 0;

    while (1) {
        led_update();

        int32_t len = udp_receive(from_ip, &from_port);
        if (len > 0) {
            sendto(SOCKET_UDP, g_buf, len, from_ip, from_port);
            echoed++;
            printf("echoed \"%s\" back to %d.%d.%d.%d:%u  (%lu total)\n", g_buf,
                   from_ip[0], from_ip[1], from_ip[2], from_ip[3], from_port, (unsigned long)echoed);
            led_flash();
        }
    }
#endif
}
