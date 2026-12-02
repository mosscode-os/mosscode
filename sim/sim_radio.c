#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "sim_radio.h"

#define GROUP "239.77.77.77"
#define PORT 47777 /* MC_SIM_RADIO_PORT chooses another "air", e.g. for parallel test runs */

static int s_sock = -1;
static uint8_t s_self[4]; /* sender id, to drop our own packets */
static struct sockaddr_in s_group;
static int64_t s_send_end;    /* ms: when the current packet is "on air" no more */
static mc_radio_config_t s_cfg;

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* SF, bandwidth and sync word in one word (the sync word 0 is the private one) */
static uint32_t air_mode(const mc_radio_config_t *c)
{
    uint32_t sync = c->sync_word ? c->sync_word : MC_RADIO_SYNC_PRIVATE;
    return (uint32_t)c->sf | (uint32_t)c->bw_x10 << 8 | sync << 24;
}

static mc_err_t r_start(void *ctx, const mc_radio_config_t *cfg)
{
    (void)ctx;
    s_cfg = *cfg;
    return s_sock >= 0 ? MC_OK : MC_ERR_IO;
}

static int r_recv(void *ctx, uint8_t *buf, int size, float *rssi, float *snr)
{
    (void)ctx;
    uint8_t pkt[4 + 8 + MC_RADIO_MAX_PACKET];
    for (;;) {
        ssize_t n = recv(s_sock, pkt, sizeof(pkt), 0);
        if (n <= 0) {
            return 0;
        }
        /* id, frequency, SF, bandwidth and sync word: only the same "channel" hears it */
        uint32_t freq, mode;
        memcpy(&freq, pkt + 4, 4);
        memcpy(&mode, pkt + 8, 4);
        if (n < 13 || memcmp(pkt, s_self, 4) == 0 || freq != s_cfg.freq_khz || mode != air_mode(&s_cfg)) {
            continue;
        }
        int len = (int)n - 12 < size ? (int)n - 12 : size;
        memcpy(buf, pkt + 12, (size_t)len);
        *rssi = -70;
        *snr = 9;
        return len;
    }
}

static mc_err_t r_send(void *ctx, const uint8_t *data, int len)
{
    (void)ctx;
    uint8_t pkt[12 + MC_RADIO_MAX_PACKET];
    uint32_t freq = s_cfg.freq_khz, mode = air_mode(&s_cfg);
    memcpy(pkt, s_self, 4);
    memcpy(pkt + 4, &freq, 4);
    memcpy(pkt + 8, &mode, 4);
    memcpy(pkt + 12, data, (size_t)len);
    if (sendto(s_sock, pkt, (size_t)len + 12, 0, (struct sockaddr *)&s_group, sizeof(s_group)) < 0) {
        return MC_ERR_IO;
    }
    s_send_end = now_ms() + mc_radio_airtime_ms_for(&s_cfg, len);
    return MC_OK;
}

static bool r_send_done(void *ctx)
{
    (void)ctx;
    return now_ms() >= s_send_end;
}

static uint16_t radio_port(void)
{
    const char *env = getenv("MC_SIM_RADIO_PORT");
    long p = env ? strtol(env, NULL, 10) : 0;
    return p > 1024 && p < 65536 ? (uint16_t)p : PORT;
}

bool sim_radio_backend(mc_radio_backend_t *out)
{
    uint16_t port = radio_port();
    s_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_sock < 0) {
        return false;
    }
    int one = 1;
    setsockopt(s_sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(s_sock, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
    struct sockaddr_in any = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_ANY)};
    struct ip_mreq mreq = {.imr_multiaddr.s_addr = inet_addr(GROUP), .imr_interface.s_addr = htonl(INADDR_LOOPBACK)};
    unsigned char loop = 1, ttl = 0; /* this computer only */
    struct in_addr lo = {.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(s_sock, (struct sockaddr *)&any, sizeof(any)) < 0 ||
        setsockopt(s_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0 ||
        setsockopt(s_sock, IPPROTO_IP, IP_MULTICAST_IF, &lo, sizeof(lo)) < 0) {
        perror("sim radio");
        close(s_sock);
        s_sock = -1;
        return false;
    }
    setsockopt(s_sock, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
    setsockopt(s_sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    fcntl(s_sock, F_SETFL, fcntl(s_sock, F_GETFL) | O_NONBLOCK);
    s_group = (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = inet_addr(GROUP)};
    mc_random(s_self, sizeof(s_self));
    *out = (mc_radio_backend_t){.start = r_start, .recv = r_recv, .send = r_send, .send_done = r_send_done};
    return true;
}
