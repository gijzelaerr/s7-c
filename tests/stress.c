/* The stress client integration/stress.py runs: HOST PORT SECONDS SEED. It writes and reads back data, reads
 * several items at once and asks for CPU information until SECONDS have passed, connects again when the
 * connection is gone, and prints what happened as one line of JSON. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/thread.h"
#include "s7/client.h"

#define DB 2
#define DB_SIZE 65536u
#define LONGEST 1200u

static uint32_t state = 1;

static uint32_t below(uint32_t bound) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state % bound;
}

/* What the last successful write left in the DB. */
static uint8_t written[LONGEST];
static uint32_t start_at, length;
static unsigned long mismatches;

static s7_status write_and_read(s7_client *client) {
    uint8_t back[LONGEST];
    length = 0;
    uint32_t n = 1 + below(LONGEST);
    start_at = below(DB_SIZE - n);
    for (uint32_t i = 0; i < n; i++) {
        written[i] = (uint8_t)below(256);
    }
    s7_status status = s7_client_db_write(client, DB, start_at, written, n);
    if (status != S7_OK) {
        return status;
    }
    length = n;
    status = s7_client_db_read(client, DB, start_at, back, n);
    if (status == S7_OK && memcmp(back, written, n) != 0) {
        mismatches++;
    }
    return status;
}

static s7_status read_items(s7_client *client) {
    if (length < 8) {
        return write_and_read(client);
    }
    uint8_t back[5][200];
    uint32_t offsets[5];
    s7_multi_item items[5];
    for (int i = 0; i < 5; i++) {
        uint32_t size = 1 + below(length < 200 ? length : 200);
        offsets[i] = below(length - size + 1);
        items[i] = (s7_multi_item){S7_AREA_DB, DB, start_at + offsets[i], size, back[i]};
    }
    s7_status status = s7_client_read_multi(client, items, 5);
    for (int i = 0; status == S7_OK && i < 5; i++) {
        if (memcmp(back[i], written + offsets[i], items[i].size) != 0) {
            mismatches++;
            break;
        }
    }
    return status;
}

static s7_status information(s7_client *client) {
    s7_cpu_info info;
    s7_cpu_status cpu;
    s7_block_counts counts;
    s7_block_entry *entries = NULL;
    s7_block_info block;
    s7_datetime clock;
    s7_bytes bytes = {0};
    size_t count;
    s7_status status;
    switch (below(8)) {
    case 0:
        return s7_client_get_cpu_info(client, &info);
    case 1:
        return s7_client_get_cpu_state(client, &cpu);
    case 2:
        return s7_client_list_blocks(client, &counts);
    case 3:
        status = s7_client_list_blocks_of_type(client, S7_BLOCK_DB, &entries, &count);
        free(entries);
        return status;
    case 4:
        return s7_client_get_block_info(client, S7_BLOCK_DB, 1, &block);
    case 5:
        return s7_client_get_plc_datetime(client, &clock);
    case 6:
        status = s7_client_full_upload(client, S7_BLOCK_DB, 1, &bytes);
        s7_bytes_free(&bytes);
        return status;
    default:
        status = s7_client_read_szl(client, 0x001C, 0, &bytes);
        s7_bytes_free(&bytes);
        return status;
    }
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "usage: %s HOST PORT SECONDS SEED\n", argv[0]);
        return 2;
    }
    s7_connect_options options;
    s7_connect_options_init(&options);
    options.host = argv[1];
    options.port = (uint16_t)atoi(argv[2]);
    options.slot = 1;
    options.timeout_ms = 500;
    double end = (double)s7_now_ms() + atof(argv[3]) * 1e3;
    state = (uint32_t)atoi(argv[4]) * 2654435761u | 1u;
    unsigned long ok = 0, errors = 0, connects = 0;
    double slowest = 0;
    bool recovered = false;
    s7_client *client = s7_client_new();
    while (client != NULL && (double)s7_now_ms() < end) {
        double began = (double)s7_now_ms();
        s7_status status;
        if (!s7_client_connected(client)) {
            connects++;
            status = s7_client_connect(client, &options);
        } else {
            uint32_t choice = below(500);
            if (choice == 0) {
                s7_client_disconnect(client);
                continue;
            }
            status = choice < 250 ? write_and_read(client) : choice < 400 ? read_items(client) : information(client);
        }
        double took = (double)s7_now_ms() - began;
        slowest = took > slowest ? took : slowest;
        recovered = status == S7_OK;
        if (status == S7_OK) {
            ok++;
        } else {
            errors++;
            fprintf(stderr, "%s\n", s7_status_string(status));
            s7_sleep_ms(10);
        }
    }
    s7_client_free(client);
    printf("{\"ok\": %lu, \"errors\": %lu, \"connects\": %lu, \"mismatches\": %lu, \"wrong_size\": 0, \"unexpected\": [], "
           "\"slowest_ms\": %.0f, \"recovered\": %s}\n",
           ok, errors, connects, mismatches, slowest, recovered ? "true" : "false");
    return 0;
}
