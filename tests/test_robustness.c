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
    printf(failures ? "robustness: %d failures\n" : "robustness: ok\n", failures);
    return failures ? 1 : 0;
}
