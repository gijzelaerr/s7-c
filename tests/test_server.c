/* s7_server on TCP with the C client: start, serve, share memory with the host program, stop. */
#include <stdio.h>
#include <string.h>

#include "s7/client.h"
#include "s7/logo_client.h"
#include "s7/server_io.h"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

int main(void) {
    s7_server *server = s7_server_new();
    CHECK(server != NULL);
    const uint8_t initial[4] = {1, 2, 3, 4};
    CHECK(s7_server_register_area(server, S7_AREA_DB, 5, initial, 4, false) == S7_OK);
    CHECK(s7_server_register_area(server, S7_AREA_DB, 6, NULL, 8, true) == S7_OK);
    uint16_t port = 0;
    CHECK(s7_server_start(server, "127.0.0.1", 0, &port) == S7_OK);
    CHECK(port != 0 && s7_server_running(server));
    CHECK(s7_server_start(server, "127.0.0.1", 0, NULL) == S7_ERR_BUSY);

    s7_connect_options o;
    s7_connect_options_init(&o);
    o.host = "127.0.0.1";
    o.port = port;
    s7_client *client = s7_client_new();
    CHECK(s7_client_connect(client, &o) == S7_OK);
    CHECK(s7_server_client_count(server) == 1);
    uint8_t got[4];
    CHECK(s7_client_db_read(client, 5, 0, got, 4) == S7_OK && memcmp(got, initial, 4) == 0);
    const uint8_t written[2] = {0xaa, 0xbb};
    CHECK(s7_client_db_write(client, 5, 1, written, 2) == S7_OK);
    CHECK(s7_server_read_area(server, S7_AREA_DB, 5, 0, got, 4) == S7_OK);
    CHECK(got[0] == 1 && got[1] == 0xaa && got[2] == 0xbb && got[3] == 4);
    CHECK(s7_server_write_area(server, S7_AREA_DB, 5, 3, written, 1) == S7_OK);
    CHECK(s7_client_db_read(client, 5, 3, got, 1) == S7_OK && got[0] == 0xaa);
    CHECK(s7_server_read_area(server, S7_AREA_DB, 5, 3, got, 2) == S7_ERR_RANGE);
    CHECK(s7_server_read_area(server, S7_AREA_DB, 9, 0, got, 1) == S7_ERR_ARGUMENT);
    /* A read-only area refuses client writes. */
    CHECK(s7_client_db_write(client, 6, 0, written, 2) == S7_ERR_PLC);
    s7_server_set_cpu_state(server, S7_SERVER_CPU_STOP);
    s7_cpu_status state;
    CHECK(s7_client_get_cpu_state(client, &state) == S7_OK && state == S7_CPU_STATUS_STOP);
    CHECK(s7_client_plc_hot_start(client) == S7_OK && s7_server_cpu_state(server) == S7_SERVER_CPU_RUN);

    /* LOGO! VM addresses live in DB 1, reached with explicit TSAPs. */
    CHECK(s7_server_register_area(server, S7_AREA_DB, 1, NULL, 64, false) == S7_OK);
    s7_client *logo = s7_client_new();
    CHECK(s7_logo_connect(logo, "127.0.0.1", 0x1000, 0x2000, port, 5000) == S7_OK);
    int32_t value = 0;
    CHECK(s7_logo_write(logo, "VW20", -1234) == S7_OK);
    CHECK(s7_logo_read(logo, "VW20", &value) == S7_OK && value == -1234);
    CHECK(s7_logo_write(logo, "V10.3", 1) == S7_OK && s7_logo_write(logo, "V10.0", 1) == S7_OK);
    CHECK(s7_logo_write(logo, "V10.3", 0) == S7_OK);
    CHECK(s7_logo_read(logo, "V10", &value) == S7_OK && value == 1);
    CHECK(s7_logo_read(logo, "V10.0", &value) == S7_OK && value == 1);
    CHECK(s7_logo_write(logo, "VD30", 70000) == S7_OK);
    CHECK(s7_logo_read(logo, "VD30", &value) == S7_OK && value == 70000);
    CHECK(s7_logo_write(logo, "V5", 256) == S7_ERR_RANGE);
    CHECK(s7_logo_read(logo, "X1", &value) != S7_OK);
    s7_client_free(logo);

    s7_server_stop(server);
    CHECK(!s7_server_running(server));
    CHECK(s7_client_db_read(client, 5, 0, got, 1) != S7_OK);
    s7_client_free(client);
    s7_server_stop(server);
    s7_server_free(server);
    if (failures) return 1;
    printf("server tests passed\n");
    return 0;
}
