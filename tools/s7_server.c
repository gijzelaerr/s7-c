/* s7-server: the C server emulator with the areas of integration/emulator.py (DB1 = bytes(range(256)) * 4,
   DB2 = 64 KiB, DB3 = 100 bytes, 100 bytes of inputs, outputs, markers, timers and counters).
   Prints "PORT <n>" once it listens and serves until its standard input closes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/protocol.h"
#include "s7/server_io.h"

int main(int argc, char **argv) {
    const char *address = "127.0.0.1";
    unsigned long port = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--address") == 0 && i + 1 < argc) {
            address = argv[++i];
        } else {
            fprintf(stderr, "usage: s7-server [--address ADDRESS] [--port N]\n");
            return 2;
        }
    }
    if (port > 65535) {
        fprintf(stderr, "error: invalid port\n");
        return 1;
    }
    s7_server *server = s7_server_new();
    if (!server) return 1;
    uint8_t db1[1024];
    for (size_t i = 0; i < sizeof db1; i++) db1[i] = (uint8_t)i;
    s7_status st = s7_server_register_area(server, S7_AREA_DB, 1, db1, sizeof db1, false);
    if (st == S7_OK) st = s7_server_register_area(server, S7_AREA_DB, 2, NULL, 65536, false);
    if (st == S7_OK) st = s7_server_register_area(server, S7_AREA_DB, 3, NULL, 100, false);
    const uint8_t others[] = {S7_AREA_PE, S7_AREA_PA, S7_AREA_MK, S7_AREA_TM, S7_AREA_CT};
    for (size_t i = 0; st == S7_OK && i < sizeof others; i++)
        st = s7_server_register_area(server, others[i], 0, NULL, 100, false);
    uint16_t bound = 0;
    if (st == S7_OK) st = s7_server_start(server, address, (uint16_t)port, &bound);
    if (st != S7_OK) {
        fprintf(stderr, "error: %s\n", s7_status_string(st));
        s7_server_free(server);
        return 1;
    }
    printf("PORT %u\n", bound);
    fflush(stdout);
    while (getchar() != EOF) {
    }
    s7_server_free(server);
    return 0;
}
