/* What goes wrong between a client and a PLC: tag addresses that do not fit, answers that stop half way, and a
   server that is stopped while a client waits for a locked area. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iso_io.h"
#include "s7/client.h"
#include "s7/server_io.h"
#include "s7/typed.h"
#include "thread.h"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

static s7_client *connect_to(uint16_t port) {
    s7_connect_options o;
    s7_connect_options_init(&o);
    o.host = "127.0.0.1";
    o.port = port;
    s7_client *client = s7_client_new();
    CHECK(s7_client_connect(client, &o) == S7_OK);
    return client;
}

static void test_tag_db_number(void) {
    s7_server *server = s7_server_new();
    uint16_t port = 0;
    CHECK(s7_server_register_area(server, S7_AREA_DB, 1, NULL, 4, false) == S7_OK);
    CHECK(s7_server_start(server, "127.0.0.1", 0, &port) == S7_OK);
    s7_client *client = connect_to(port);
    s7_tag tag;
    s7_tag_dialect dialect;
    const char *address = "DB1.DBB0:BYTE";
    CHECK(s7_parse_tag(address, strlen(address), false, &tag, &dialect) == S7_OK);
    s7_value *values = NULL;
    size_t count = 0;
    CHECK(s7_client_read_tag(client, &tag, &values, &count) == S7_OK && count == 1);
    tag.db = 65537;
    CHECK(s7_client_write_tag(client, &tag, values, count) == S7_ERR_RANGE);
    s7_values_free(values, count);
    CHECK(s7_client_read_tag(client, &tag, &values, &count) == S7_ERR_RANGE);
    s7_client_free(client);
    s7_server_free(server);
}

/* A PLC that answers an SZL request with a first fragment and refuses the next one. */
static void half_an_szl(void *argument) {
    s7_socket listener = *(s7_socket *)argument, s;
    if (s7_net_accept(listener, 5000, &s) != S7_OK) return;
    s7_bytes b;
    static const uint8_t cc[] = {9, 0xD0, 0, 1, 0, 1, 0, 0xC0, 1, 0x0A};
    if (s7_iso_recv_tpdu(s, &b, 5000) == S7_OK) s7_bytes_free(&b);
    s7_iso_send_tpdu(s, cc, sizeof cc, 5000);
    static const uint8_t setup[] = {0x32, 3, 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0xF0, 0, 0, 1, 0, 1, 1, 0xE0};
    static const uint8_t first[] = {0x32, 7, 0,    0,    0, 0, 0, 12, 0, 14, 0,    1, 0x12, 8, 0x12, 0x84, 1, 1, 7,
                                    1,    0, 0,    0xFF, 9, 0, 10, 0, 0x11, 0, 0, 0, 2,    0, 1,    0xAA, 0xBB};
    static const uint8_t refused[] = {0x32, 7,    0, 0, 0, 0, 0, 12,   0,    4,    0, 1, 0x12,
                                      8,    0x12, 0x84, 1, 1, 7, 0, 0xD4, 0x01, 0x0A, 0, 0, 0};
    const struct {
        const uint8_t *data;
        size_t size;
    } replies[] = {{setup, sizeof setup}, {first, sizeof first}, {refused, sizeof refused}};
    for (size_t i = 0; i < 3; i++) {
        if (s7_iso_recv_pdu(s, &b, 5000) != S7_OK) break;
        uint8_t reply[64];
        memcpy(reply, replies[i].data, replies[i].size);
        memcpy(reply + 4, b.data + 4, 2); /* the request's reference */
        s7_bytes_free(&b);
        s7_iso_send_pdu(s, reply, replies[i].size, 5000);
    }
    size_t got;
    uint8_t rest[16];
    s7_net_recv_some(s, rest, sizeof rest, 5000, &got); /* until the client leaves */
    s7_net_close(s);
}

static void test_refused_fragment(void) {
    s7_socket listener;
    uint16_t port = 0;
    CHECK(s7_net_listen("127.0.0.1", 0, &listener, &port) == S7_OK);
    s7_thread thread;
    CHECK(s7_thread_start(&thread, half_an_szl, &listener));
    s7_client *client = connect_to(port);
    s7_bytes out = {NULL, 0};
    CHECK(s7_client_read_szl(client, 0x0011, 0, &out) == S7_ERR_PLC);
    CHECK(s7_client_last_plc_error(client) == 0xD401);
    s7_client_free(client);
    s7_thread_join(thread);
    s7_net_close(listener);
}

/* A PLC whose STRING declares another length in the second reply than in the first. */
static void growing_string(void *argument) {
    s7_socket listener = *(s7_socket *)argument, s;
    if (s7_net_accept(listener, 5000, &s) != S7_OK) return;
    s7_bytes b;
    static const uint8_t cc[] = {9, 0xD0, 0, 1, 0, 1, 0, 0xC0, 1, 0x0A};
    if (s7_iso_recv_tpdu(s, &b, 5000) == S7_OK) s7_bytes_free(&b);
    s7_iso_send_tpdu(s, cc, sizeof cc, 5000);
    static const uint8_t setup[] = {0x32, 3, 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0xF0, 0, 0, 1, 0, 1, 1, 0xE0};
    static const uint8_t header[] = {0x32, 3, 0, 0, 0, 0, 0, 2, 0, 6, 0, 0, 4, 1, 0xFF, 4, 0, 16, 1, 1};
    static const uint8_t longer[] = {0x32, 3, 0, 0, 0, 0, 0, 2, 0, 7, 0, 0, 4, 1, 0xFF, 4, 0, 24, 254, 254, 'A'};
    const struct {
        const uint8_t *data;
        size_t size;
    } replies[] = {{setup, sizeof setup}, {header, sizeof header}, {longer, sizeof longer}};
    for (size_t i = 0; i < 3; i++) {
        if (s7_iso_recv_pdu(s, &b, 5000) != S7_OK) break;
        uint8_t reply[64];
        memcpy(reply, replies[i].data, replies[i].size);
        memcpy(reply + 4, b.data + 4, 2); /* the request's reference */
        s7_bytes_free(&b);
        s7_iso_send_pdu(s, reply, replies[i].size, 5000);
    }
    size_t got;
    uint8_t rest[16];
    s7_net_recv_some(s, rest, sizeof rest, 5000, &got); /* until the client leaves */
    s7_net_close(s);
}

static void test_growing_string(void) {
    s7_socket listener;
    uint16_t port = 0;
    CHECK(s7_net_listen("127.0.0.1", 0, &listener, &port) == S7_OK);
    s7_thread thread;
    CHECK(s7_thread_start(&thread, growing_string, &listener));
    s7_client *client = connect_to(port);
    uint8_t chars[254];
    size_t length = 0;
    CHECK(s7_client_db_read_string(client, 1, 0, chars, sizeof chars, &length) == S7_ERR_TRUNCATED);
    CHECK(length == 0);
    s7_client_free(client);
    s7_thread_join(thread);
    s7_net_close(listener);
}

static void stop_server(void *argument) { s7_server_stop(argument); }

static void test_stop_with_locked_area(void) {
    s7_server *server = s7_server_new();
    uint16_t port = 0;
    CHECK(s7_server_register_area(server, S7_AREA_DB, 1, NULL, 4, false) == S7_OK);
    CHECK(s7_server_start(server, "127.0.0.1", 0, &port) == S7_OK);
    s7_client *client = connect_to(port);
    CHECK(s7_server_lock_area(server, S7_AREA_DB, 1) == S7_OK);
    static const uint8_t data[4] = {1, 2, 3, 4};
    CHECK(s7_client_as_db_write(client, 1, 0, data, 4) == S7_OK);
    s7_sleep_ms(200); /* the server now waits for the area */
    s7_thread other;
    CHECK(s7_thread_start(&other, stop_server, server)); /* two threads may stop it at once */
    s7_server_stop(server);
    s7_thread_join(other);
    CHECK(s7_client_wait_as_completion(client, 5000) != S7_OK);
    uint8_t now[4] = {9, 9, 9, 9};
    CHECK(s7_server_read_area(server, S7_AREA_DB, 1, 0, now, 4) == S7_OK);
    CHECK(now[0] == 0 && now[3] == 0); /* the locked area was left alone */
    s7_client_free(client);
    s7_server_free(server);
}

static void test_bool_array_text(void) {
    static const char *addresses[] = {"DB1.DBX9.4:BOOL[6]", "M9.4:BOOL[6]", "I0.0:BOOL[16]"};
    for (size_t i = 0; i < 3; i++) {
        s7_tag tag;
        s7_tag_dialect dialect;
        char text[64];
        CHECK(s7_parse_tag(addresses[i], strlen(addresses[i]), true, &tag, &dialect) == S7_OK);
        CHECK(s7_render_plc4x(&tag, text, sizeof text, NULL) == S7_OK && strcmp(text, addresses[i]) == 0);
    }
}

int main(void) {
    test_tag_db_number();
    test_bool_array_text();
    test_refused_fragment();
    test_growing_string();
    test_stop_with_locked_area();
    if (failures) fprintf(stderr, "%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
