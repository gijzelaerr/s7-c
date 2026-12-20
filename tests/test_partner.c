/* Two C partners over TCP: BSEND blocks (one data unit and fragmented), USEND frames, the asynchronous
   operations and both directions. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/partner_io.h"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

static int callbacks;
static void on_recv(void *context, const s7_partner_data *data) {
    (void)context;
    if (data->count == 0 && data->items[0].size == 3) callbacks++;
}

int main(void) {
    s7_partner_options o;
    s7_partner_options_init(&o);
    o.port = 0;
    s7_partner *passive = s7_partner_new(false, &o);
    CHECK(s7_partner_start(passive, "127.0.0.1", NULL) == S7_OK);
    CHECK(s7_partner_get_status(passive) == S7_PARTNER_RUNNING);
    o.port = s7_partner_listen_port(passive);
    CHECK(o.port != 0);
    o.pdu_length = 240;
    s7_partner *active = s7_partner_new(true, &o);
    CHECK(s7_partner_start(active, NULL, "127.0.0.1") == S7_OK);
    CHECK(s7_partner_wait_connected(passive, 5000) == S7_OK);
    CHECK(s7_partner_pdu_length(active) == 240 && s7_partner_pdu_length(passive) == 240);

    /* A small block in one data unit, then 10000 bytes in many. */
    const uint8_t hello[] = "hello";
    CHECK(s7_partner_as_b_recv(passive) == S7_OK);
    CHECK(s7_partner_b_send(active, 7, hello, 5) == S7_OK);
    s7_partner_data got;
    CHECK(s7_partner_wait_as_b_recv(passive, 5000, &got) == S7_OK);
    CHECK(got.count == 0 && got.r_id == 7 && got.items[0].size == 5 && memcmp(got.items[0].data, hello, 5) == 0);
    s7_partner_data_free(&got);

    uint8_t *big = malloc(10000);
    for (size_t i = 0; i < 10000; i++) big[i] = (uint8_t)(i * 31);
    CHECK(s7_partner_as_b_send(active, 9, big, 10000) == S7_OK);
    CHECK(s7_partner_b_recv(passive, 5000, &got) == S7_OK);
    CHECK(s7_partner_wait_as_b_send(active, 5000) == S7_OK);
    CHECK(got.r_id == 9 && got.items[0].size == 10000 && memcmp(got.items[0].data, big, 10000) == 0);
    s7_partner_data_free(&got);
    free(big);

    /* The passive partner sends too; a USEND frame of three blocks. */
    s7_partner_set_recv_callback(active, on_recv, NULL);
    CHECK(s7_partner_as_b_recv(active) == S7_OK);
    CHECK(s7_partner_b_send(passive, 1, (const uint8_t *)"abc", 3) == S7_OK);
    CHECK(s7_partner_wait_as_b_recv(active, 5000, &got) == S7_OK && got.items[0].size == 3);
    s7_partner_data_free(&got);
    CHECK(callbacks == 1);
    const uint8_t *items[3] = {(const uint8_t *)"x", (const uint8_t *)"yz", (const uint8_t *)"123"};
    const size_t sizes[3] = {1, 2, 3};
    CHECK(s7_partner_u_send(active, 3, items, sizes, 3) == S7_OK);
    CHECK(s7_partner_b_recv(passive, 5000, &got) == S7_OK);
    CHECK(got.count == 3 && got.r_id == 3 && got.items[1].size == 2 && memcmp(got.items[2].data, "123", 3) == 0);
    s7_partner_data_free(&got);
    /* Nothing more comes: a receive times out. */
    CHECK(s7_partner_b_recv(passive, 50, &got) == S7_ERR_TIMEOUT);
    /* Too big for one block or one PDU. */
    CHECK(s7_partner_b_send(active, 0, (const uint8_t *)"", 65535) == S7_ERR_RANGE);
    const uint8_t *large[1] = {calloc(300, 1)};
    const size_t large_size[1] = {300};
    CHECK(s7_partner_u_send(active, 0, large, large_size, 1) == S7_ERR_RANGE);
    free((void *)large[0]);

    s7_partner_stats stats;
    s7_partner_get_stats(passive, &stats);
    CHECK(stats.bytes_received == 5 + 10000 + 6 && stats.bytes_sent == 3);
    s7_partner_stop(active);
    CHECK(s7_partner_b_recv(passive, 2000, &got) != S7_OK);
    s7_partner_free(active);
    s7_partner_free(passive);
    if (failures) return 1;
    printf("partner tests passed\n");
    return 0;
}
