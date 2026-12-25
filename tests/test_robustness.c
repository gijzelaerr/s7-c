/* The client against a scripted PLC that answers late, twice or without end. */
#include <stdio.h>
#include <string.h>

#include "../src/iso_io.h"
#include "../src/thread.h"
#include "s7/client.h"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

enum { WAIT = 5000 };

/* Answer a read of one byte with the reference `reference` and the value `value`. */
static void answer(s7_socket s, const s7_bytes *request, int offset, uint8_t value) {
    uint16_t reference = (uint16_t)((request->data[4] << 8 | request->data[5]) + offset);
    const uint8_t reply[] = {0x32, 3,    0, 0, (uint8_t)(reference >> 8), (uint8_t)reference, 0, 2, 0, 5, 0, 0, 4, 1,
                             0xff, 0x04, 0, 8, value};
    CHECK(s7_iso_send_pdu(s, reply, sizeof reply, WAIT) == S7_OK);
}

static void plc(void *argument) {
    s7_socket s;
    CHECK(s7_net_accept(*(s7_socket *)argument, WAIT, &s) == S7_OK);
    s7_bytes b;
    CHECK(s7_iso_recv_tpdu(s, &b, WAIT) == S7_OK);
    s7_bytes_free(&b);
    const uint8_t confirm[] = {6, 0xd0, 0, 1, 0, 1, 0};
    CHECK(s7_iso_send_tpdu(s, confirm, sizeof confirm, WAIT) == S7_OK);
    CHECK(s7_iso_recv_pdu(s, &b, WAIT) == S7_OK);
    const uint8_t setup[] = {0x32, 3, 0, 0, b.data[4], b.data[5], 0, 8, 0, 0, 0, 0, 0xf0, 0, 0, 1, 0, 1, 0, 240};
    CHECK(s7_iso_send_pdu(s, setup, sizeof setup, WAIT) == S7_OK);
    s7_bytes_free(&b);

    /* Two stale replies come before the right one. */
    CHECK(s7_iso_recv_pdu(s, &b, WAIT) == S7_OK);
    answer(s, &b, -2, 1);
    answer(s, &b, -1, 2);
    answer(s, &b, 0, 3);
    s7_bytes_free(&b);

    /* Empty data TPDUs that never end the reply, until the client closes the connection. */
    CHECK(s7_iso_recv_pdu(s, &b, WAIT) == S7_OK);
    s7_bytes_free(&b);
    const uint8_t more[] = {2, 0xf0, 0};
    for (int i = 0; i < 100 && s7_iso_send_tpdu(s, more, sizeof more, WAIT) == S7_OK; i++) s7_sleep_ms(50);
    s7_net_close(s);
}

/* A PLC that agrees to four requests at once and answers each batch of them backwards. */
static void parallel_plc(void *argument) {
    s7_socket s;
    CHECK(s7_net_accept(*(s7_socket *)argument, WAIT, &s) == S7_OK);
    s7_bytes b;
    CHECK(s7_iso_recv_tpdu(s, &b, WAIT) == S7_OK);
    s7_bytes_free(&b);
    const uint8_t confirm[] = {6, 0xd0, 0, 1, 0, 1, 0};
    CHECK(s7_iso_send_tpdu(s, confirm, sizeof confirm, WAIT) == S7_OK);
    CHECK(s7_iso_recv_pdu(s, &b, WAIT) == S7_OK);
    CHECK(b.data[13] == 8 && b.data[15] == 8 && b.data[16] == 3 && b.data[17] == 0xc0);
    const uint8_t setup[] = {0x32, 3, 0, 0, b.data[4], b.data[5], 0, 8, 0, 0, 0, 0, 0xf0, 0, 0, 4, 0, 5, 0, 240};
    CHECK(s7_iso_send_pdu(s, setup, sizeof setup, WAIT) == S7_OK);
    s7_bytes_free(&b);

    enum { BATCH = 4, CHUNK = 222 };
    for (int batch = 0; batch < 3; batch++) {
        s7_bytes jobs[BATCH];
        for (int i = 0; i < BATCH; i++) CHECK(s7_iso_recv_pdu(s, &jobs[i], WAIT) == S7_OK);
        for (int i = BATCH - 1; i >= 0; i--) {
            const uint8_t *d = jobs[i].data;
            unsigned count = (unsigned)(d[16] << 8 | d[17]), db = (unsigned)(d[18] << 8 | d[19]);
            unsigned start = (unsigned)(d[21] << 16 | d[22] << 8 | d[23]) / 8;
            uint8_t reply[18 + CHUNK] = {0x32, 3, 0, 0, d[4], d[5], 0, 2, 0, 0, 0, 0, 4, 1, 0xff, 4};
            size_t size = 18 + count;
            CHECK(count <= CHUNK);
            if (db == 2 && (i == 1 || i == 2)) { /* refused, each with a code of its own */
                reply[14] = i == 1 ? 5 : 10;
                reply[15] = 0;
                count = 0;
                size = 18;
            }
            reply[8] = (uint8_t)((count + 4) >> 8);
            reply[9] = (uint8_t)(count + 4);
            reply[16] = (uint8_t)(count * 8 >> 8);
            reply[17] = (uint8_t)(count * 8);
            for (unsigned k = 0; k < count; k++) reply[18 + k] = (uint8_t)((start + k) * 7 >> 3);
            CHECK(s7_iso_send_pdu(s, reply, size, WAIT) == S7_OK);
        }
        for (int i = 0; i < BATCH; i++) s7_bytes_free(&jobs[i]);
    }
    s7_net_close(s);
}

static void test_parallel_reads(void) {
    s7_socket listener;
    uint16_t port;
    CHECK(s7_net_listen("127.0.0.1", 0, &listener, &port) == S7_OK);
    s7_thread thread;
    CHECK(s7_thread_start(&thread, parallel_plc, &listener));
    s7_connect_options o;
    s7_connect_options_init(&o);
    o.host = "127.0.0.1";
    o.port = port;
    o.timeout_ms = 2000;
    s7_client *client = s7_client_new();
    CHECK(s7_client_connect(client, &o) == S7_OK);
    static uint8_t data[4 * 222];
    for (int round = 0; round < 3; round++) {
        memset(data, 0, sizeof data);
        /* The middle read is refused; the connection and the replies after it stay usable. */
        s7_status st = s7_client_db_read(client, round == 1 ? 2 : 1, 0, data, sizeof data);
        CHECK(st == (round == 1 ? S7_ERR_PLC : S7_OK));
        if (round == 1) {
            CHECK(s7_client_last_plc_error(client) == 5);
            continue;
        }
        size_t wrong = 0;
        for (size_t k = 0; k < sizeof data; k++) wrong += data[k] != (uint8_t)(k * 7 >> 3);
        CHECK(wrong == 0);
    }
    CHECK(s7_client_connected(client));
    s7_thread_join(thread);
    s7_client_free(client);
    s7_net_close(listener);
}

int main(void) {
    s7_socket listener;
    uint16_t port;
    CHECK(s7_net_init() == S7_OK);
    CHECK(s7_net_listen("127.0.0.1", 0, &listener, &port) == S7_OK);
    s7_thread thread;
    CHECK(s7_thread_start(&thread, plc, &listener));

    s7_connect_options o;
    s7_connect_options_init(&o);
    o.host = "127.0.0.1";
    o.port = port;
    o.timeout_ms = 300;
    s7_client *client = s7_client_new();
    CHECK(s7_client_connect(client, &o) == S7_OK);
    uint8_t value = 0;
    CHECK(s7_client_db_read(client, 1, 0, &value, 1) == S7_OK && value == 3);
    uint64_t started = s7_now_ms();
    CHECK(s7_client_db_read(client, 1, 0, &value, 1) == S7_ERR_TIMEOUT);
    CHECK(s7_now_ms() - started < 3000);
    CHECK(!s7_client_connected(client));

    s7_thread_join(thread);
    s7_client_free(client);
    s7_net_close(listener);
    test_parallel_reads();
    printf(failures ? "robustness: %d failures\n" : "robustness: ok\n", failures);
    return failures ? 1 : 0;
}
