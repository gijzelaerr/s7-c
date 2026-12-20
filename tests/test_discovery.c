/* DCP Identify over a simulated Ethernet link: two devices answer Identify-All (one twice, one other frame
   is noise); Identify by MAC finds one device or times out. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "s7/discovery_io.h"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

typedef struct {
    uint8_t frames[8][128];
    size_t sizes[8];
    size_t count, next;
    size_t sent_size;
    uint8_t sent_dst[6];
} network;

static const uint8_t local[6] = {0x02, 0, 0, 0, 0, 1};
static const uint8_t plc1[6] = {0x00, 0x1b, 0x1b, 0x12, 0x34, 0x56};
static const uint8_t plc2[6] = {0x00, 0x1b, 0x1b, 0xab, 0xcd, 0xef};

static size_t put16(uint8_t *p, unsigned v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
    return 2;
}

/* An Identify response from `src` with a station name, a device family and optionally an IP block. */
static void answer(network *n, const uint8_t src[6], uint32_t xid, const char *name, bool with_ip) {
    uint8_t *f = n->frames[n->count];
    size_t at = 0;
    memcpy(f, local, 6);
    memcpy(f + 6, src, 6);
    at = 12;
    at += put16(f + at, 0x8892);
    at += put16(f + at, 0xFEFF);
    f[at++] = 0x05;
    f[at++] = 0x01;
    at += put16(f + at, xid >> 16);
    at += put16(f + at, xid & 0xffff);
    at += put16(f + at, 0);
    size_t length_at = at;
    at += 2;
    size_t start = at;
    size_t len = strlen(name) + 2;
    f[at++] = 2;
    f[at++] = 2;
    at += put16(f + at, (unsigned)len);
    at += put16(f + at, 0);
    memcpy(f + at, name, strlen(name));
    at += strlen(name);
    if (len % 2) f[at++] = 0;
    f[at++] = 2;
    f[at++] = 1;
    at += put16(f + at, 8);
    at += put16(f + at, 0);
    memcpy(f + at, "S71500", 6);
    at += 6;
    if (with_ip) {
        f[at++] = 1;
        f[at++] = 2;
        at += put16(f + at, 14);
        at += put16(f + at, 1);
        const uint8_t addresses[12] = {192, 168, 0, 10, 255, 255, 255, 0, 192, 168, 0, 1};
        memcpy(f + at, addresses, 12);
        at += 12;
    }
    put16(f + length_at, (unsigned)(at - start));
    n->sizes[n->count++] = at;
}

static uint32_t sent_xid;
static s7_status fake_send(void *context, const uint8_t *frame, size_t size) {
    network *n = context;
    n->sent_size = size;
    memcpy(n->sent_dst, frame, 6);
    sent_xid = (uint32_t)frame[18] << 24 | (uint32_t)frame[19] << 16 | (uint32_t)frame[20] << 8 | frame[21];
    n->count = n->next = 0;
    const uint8_t broadcast[6] = {0x01, 0x0e, 0xcf, 0, 0, 0};
    bool all = memcmp(frame, broadcast, 6) == 0;
    if (all || memcmp(frame, plc1, 6) == 0) answer(n, plc1, sent_xid, "plc-one", true);
    if (all) {
        answer(n, plc2, sent_xid + 1, "stale", true); /* another request's answer */
        answer(n, plc2, sent_xid, "plc-two", false);
        answer(n, plc1, sent_xid, "plc-one", true); /* a repeat */
    }
    return S7_OK;
}

static s7_status fake_receive(void *context, uint8_t *frame, size_t capacity, size_t *size, int timeout_ms) {
    network *n = context;
    (void)timeout_ms;
    if (n->next >= n->count) return S7_ERR_TIMEOUT;
    if (n->sizes[n->next] > capacity) return S7_ERR_IO;
    memcpy(frame, n->frames[n->next], n->sizes[n->next]);
    *size = n->sizes[n->next++];
    return S7_OK;
}

int main(void) {
    network n;
    memset(&n, 0, sizeof n);
    s7_dcp_link link = {&n, {0}, fake_send, fake_receive};
    memcpy(link.mac, local, 6);
    s7_dcp_result *devices = NULL;
    size_t count = 0;
    CHECK(s7_dcp_discover(&link, 200, &devices, &count) == S7_OK);
    CHECK(n.sent_size == 60);
    CHECK(count == 2);
    if (count == 2) {
        CHECK(strcmp(devices[0].name, "plc-one") == 0 && strcmp(devices[0].ip, "192.168.0.10") == 0);
        CHECK(strcmp(devices[0].netmask, "255.255.255.0") == 0 && strcmp(devices[0].gateway, "192.168.0.1") == 0);
        CHECK(strcmp(devices[0].mac, "00:1b:1b:12:34:56") == 0 && strcmp(devices[0].family, "S71500") == 0);
        CHECK(strcmp(devices[1].name, "plc-two") == 0 && devices[1].ip[0] == '\0');
    }
    free(devices);
    s7_dcp_result one;
    CHECK(s7_dcp_identify(&link, "00:1B:1B:12:34:56", 200, &one) == S7_OK && strcmp(one.name, "plc-one") == 0);
    CHECK(memcmp(n.sent_dst, plc1, 6) == 0);
    CHECK(s7_dcp_identify(&link, "00:00:00:00:00:01", 50, &one) == S7_ERR_TIMEOUT);
    CHECK(s7_dcp_identify(&link, "not a mac", 50, &one) == S7_ERR_ARGUMENT);
    s7_dcp_socket *socket = NULL;
    s7_status st = s7_dcp_open("203.0.113.77", &socket);
    CHECK(st == S7_ERR_ARGUMENT || st == S7_ERR_UNSUPPORTED || st == S7_ERR_AUTH);
    if (failures) return 1;
    printf("discovery tests passed\n");
    return 0;
}
