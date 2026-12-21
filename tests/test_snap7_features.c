/* What Snap7 offers beyond python-snap7's synchronous calls: asynchronous jobs, the execution time, offline
   block info, and the server's events, masks, area locks and read/write callback. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/client.h"
#include "s7/server_io.h"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

/* A DB block as a PLC stores it: the compact header, 4 bytes of MC7 code and the footer. */
static void make_block(uint8_t block[96]) {
    memset(block, 0, 96);
    block[0] = 0x70;
    block[1] = 0x70;
    block[2] = 0x01;
    block[3] = 0x01; /* flags */
    block[4] = 0x05; /* language DB */
    block[5] = 0x0A; /* sub-block type DB */
    block[6] = 0x00;
    block[7] = 0x07; /* DB 7 */
    block[11] = 96;  /* load size */
    block[16] = 0x01; block[17] = 0x02; block[18] = 0x03; block[19] = 0x04; block[20] = 0x22; block[21] = 0x2D;
    block[26] = 0x22; block[27] = 0x2E;
    block[29] = 0x14; /* SBB length 20 */
    block[33] = 0x08; /* local data 8 */
    block[35] = 0x04; /* MC7 length 4 */
    uint8_t *footer = block + 96 - 56;
    memcpy(footer + 20, "AUTHOR  ", 8);
    memcpy(footer + 28, "FAM", 3);
    memcpy(footer + 36, "MYDB    ", 8);
}

static void test_pg_block_info(void) {
    uint8_t block[96];
    make_block(block);
    s7_block_info info;
    CHECK(s7_decode_pg_block_info(block, sizeof block, &info) == S7_OK);
    CHECK(info.number == 7 && info.language == 5 && info.flags == 1);
    CHECK(info.block_type == 0x0A && info.sub_block_type == 0x0A);
    CHECK(info.load_size == 96 && info.mc7_size == 4 && info.sbb_size == 20 && info.local_data_size == 8);
    static const uint8_t code_date[6] = {1, 2, 3, 4, 0x22, 0x2D};
    CHECK(memcmp(info.code_date, code_date, 6) == 0 && info.interface_date[4] == 0x22 && info.interface_date[5] == 0x2E);
    CHECK(strcmp(info.author, "AUTHOR") == 0 && strcmp(info.family, "FAM") == 0 && strcmp(info.header, "MYDB") == 0);
    CHECK(info.checksum == 0 && info.version == 0);
    /* Snap7's CheckBlock: the size must be the header's load size, and the footer must follow the code */
    CHECK(s7_decode_pg_block_info(block, 95, &info) == S7_ERR_MALFORMED);
    CHECK(s7_decode_pg_block_info(block, 35, &info) == S7_ERR_TRUNCATED);
    block[35] = 40; /* the code would run into the footer */
    CHECK(s7_decode_pg_block_info(block, sizeof block, &info) == S7_ERR_MALFORMED);
}

typedef struct {
    s7_server_event events[64];
    int count;
    int reads;
} recorder;

static void record(void *context, const s7_server_event *e) {
    recorder *r = context;
    if (r->count < 64) r->events[r->count++] = *e;
}

static void count_read(void *context, const s7_server_event *e) {
    recorder *r = context;
    if (e->code == S7_EVC_DATA_READ) r->reads++;
}

typedef struct {
    int calls;
    s7_client_op op;
    s7_status result;
} completion;

static void completed(void *context, s7_client_op op, s7_status result) {
    completion *c = context;
    c->calls++;
    c->op = op;
    c->result = result;
}

/* The rw callback: reads of DB 9 return start, start+1, ...; writes are recorded. */
static uint8_t rw_written[8];
static uint32_t rw_sender;
static bool rw(void *context, uint32_t sender, const s7_server_access *access, uint8_t *data) {
    (void)context;
    rw_sender = sender;
    if (access->code != S7_AREA_DB || access->index != 9) return false;
    if (access->write)
        memcpy(rw_written, data, access->size < 8 ? access->size : 8);
    else
        for (uint32_t i = 0; i < access->size; i++) data[i] = (uint8_t)(access->start + i);
    return true;
}

static bool has_event(const recorder *r, uint32_t code) {
    for (int i = 0; i < r->count; i++)
        if (r->events[i].code == code) return true;
    return false;
}

int main(void) {
    test_pg_block_info();

    s7_server *server = s7_server_new();
    recorder events = {0};
    s7_server_set_events_callback(server, record, &events);
    s7_server_set_read_events_callback(server, count_read, &events);
    CHECK(s7_server_get_mask(server, S7_MASK_EVENT) == 0xFFFFFFFFu && s7_server_get_mask(server, S7_MASK_LOG) == 0xFFFFFFFFu);
    CHECK(s7_server_set_mask(server, 7, 0) == S7_ERR_ARGUMENT);
    CHECK(s7_server_register_area(server, S7_AREA_DB, 1, NULL, 64, false) == S7_OK);
    CHECK(s7_server_register_area(server, S7_AREA_MK, 0, NULL, 16, false) == S7_OK);
    uint16_t port = 0;
    CHECK(s7_server_start(server, "127.0.0.1", 0, &port) == S7_OK);
    CHECK(has_event(&events, S7_EVC_SERVER_STARTED));

    s7_connect_options o;
    s7_connect_options_init(&o);
    o.host = "127.0.0.1";
    o.port = port;
    s7_client *client = s7_client_new();
    CHECK(s7_client_connect(client, &o) == S7_OK);
    CHECK(s7_client_exec_time(client) == 0);

    /* data events: SrvArea code, DB number, start and size, and the client's address as sender */
    const uint8_t w[4] = {9, 8, 7, 6};
    events.count = 0;
    CHECK(s7_client_db_write(client, 1, 10, w, 4) == S7_OK);
    uint8_t got[16];
    CHECK(s7_client_mb_read(client, 2, got, 3) == S7_OK);
    CHECK(events.count == 2 && events.reads == 1);
    CHECK(events.events[0].code == S7_EVC_DATA_WRITE && events.events[0].param1 == S7_SRV_AREA_DB);
    CHECK(events.events[0].param2 == 1 && events.events[0].param3 == 10 && events.events[0].param4 == 4);
    CHECK(events.events[0].sender == 0x7F000001u && events.events[0].ret_code == 0);
    CHECK(events.events[1].code == S7_EVC_DATA_READ && events.events[1].param1 == S7_SRV_AREA_MK);
    CHECK(events.events[1].param3 == 2 && events.events[1].param4 == 3);
    char text[64];
    CHECK(s7_server_event_text(&events.events[1], text, sizeof text) == strlen("Read operation completed"));
    CHECK(strcmp(text, "Read operation completed") == 0);
    s7_server_event unknown = {0, 0, 0x1234, 0, 0, 0, 0, 0};
    s7_server_event_text(&unknown, text, sizeof text);
    CHECK(strcmp(text, "Event code: 0x001234") == 0);
    /* a refused item makes no data event */
    events.count = 0;
    CHECK(s7_client_db_read(client, 99, 0, got, 1) == S7_ERR_PLC && events.count == 0);

    /* the queue keeps what passes the log mask, the callback what passes the event mask */
    s7_server_event e;
    while (s7_server_pick_event(server, &e)) {
    }
    CHECK(s7_server_set_mask(server, S7_MASK_LOG, S7_EVC_DATA_WRITE) == S7_OK);
    CHECK(s7_server_set_mask(server, S7_MASK_EVENT, S7_EVC_DATA_READ) == S7_OK);
    events.count = 0;
    CHECK(s7_client_db_write(client, 1, 0, w, 1) == S7_OK && s7_client_db_read(client, 1, 0, got, 1) == S7_OK);
    CHECK(events.count == 1 && events.events[0].code == S7_EVC_DATA_READ);
    CHECK(s7_server_pick_event(server, &e) && e.code == S7_EVC_DATA_WRITE && !s7_server_pick_event(server, &e));
    CHECK(s7_client_db_write(client, 1, 0, w, 1) == S7_OK);
    s7_server_clear_events(server);
    CHECK(!s7_server_pick_event(server, &e));
    s7_server_set_mask(server, S7_MASK_LOG, 0xFFFFFFFFu);
    s7_server_set_mask(server, S7_MASK_EVENT, 0xFFFFFFFFu);

    /* an asynchronous job, its callback and its execution time */
    completion done = {0};
    s7_client_set_as_callback(client, completed, &done);
    CHECK(s7_client_check_as_completion(client) == S7_ERR_ARGUMENT);
    uint8_t async_out[4] = {0};
    CHECK(s7_client_as_db_read(client, 1, 10, async_out, 4) == S7_OK);
    CHECK(s7_client_wait_as_completion(client, 5000) == S7_OK && memcmp(async_out, w, 4) == 0);
    CHECK(done.calls == 1 && done.op == S7_OP_READ_AREA && done.result == S7_OK);
    CHECK(s7_client_check_as_completion(client) == S7_ERR_ARGUMENT);
    CHECK(s7_client_as_db_read(client, 99, 0, async_out, 1) == S7_OK);
    CHECK(s7_client_wait_as_completion(client, 5000) == S7_ERR_PLC && done.calls == 2);

    /* a locked area holds off the job, and the client is the job's until it completes */
    CHECK(s7_server_lock_area(server, S7_AREA_DB, 7) == S7_ERR_ARGUMENT);
    CHECK(s7_server_lock_area(server, S7_AREA_DB, 1) == S7_OK);
    CHECK(s7_client_as_db_read(client, 1, 10, async_out, 4) == S7_OK);
    CHECK(s7_client_as_db_read(client, 1, 10, async_out, 4) == S7_ERR_BUSY);
    CHECK(s7_client_mb_read(client, 0, got, 1) == S7_ERR_BUSY);
    CHECK(s7_client_wait_as_completion(client, 150) == S7_ERR_TIMEOUT);
    const uint8_t changed[4] = {1, 1, 1, 1};
    CHECK(s7_server_write_area(server, S7_AREA_DB, 1, 10, changed, 4) == S7_OK);
    CHECK(s7_server_unlock_area(server, S7_AREA_DB, 1) == S7_OK);
    CHECK(s7_server_unlock_area(server, S7_AREA_DB, 1) == S7_ERR_ARGUMENT);
    CHECK(s7_client_wait_as_completion(client, 5000) == S7_OK && memcmp(async_out, changed, 4) == 0);
    CHECK(s7_client_exec_time(client) >= 100);
    CHECK(s7_client_mb_read(client, 0, got, 1) == S7_OK);
    s7_client_set_as_callback(client, NULL, NULL);

    /* the other asynchronous jobs */
    CHECK(s7_client_as_mb_write(client, 4, w, 2) == S7_OK && s7_client_wait_as_completion(client, 5000) == S7_OK);
    CHECK(s7_client_as_mb_read(client, 4, got, 2) == S7_OK && s7_client_wait_as_completion(client, 5000) == S7_OK);
    CHECK(got[0] == 9 && got[1] == 8);
    s7_bytes bytes = {0};
    CHECK(s7_client_as_db_get(client, 1, 0, &bytes) == S7_OK && s7_client_wait_as_completion(client, 5000) == S7_OK);
    CHECK(bytes.size == 64);
    s7_bytes_free(&bytes);
    CHECK(s7_client_as_db_fill(client, 1, 0x5A, 0) == S7_OK && s7_client_wait_as_completion(client, 5000) == S7_OK);
    CHECK(s7_client_db_read(client, 1, 63, got, 1) == S7_OK && got[0] == 0x5A);
    CHECK(s7_client_as_full_upload(client, S7_BLOCK_DB, 1, &bytes) == S7_OK);
    CHECK(s7_client_wait_as_completion(client, 5000) == S7_OK);
    s7_block_info info;
    CHECK(s7_decode_pg_block_info(bytes.data, bytes.size, &info) == S7_OK && info.number == 1 && info.mc7_size == 64);
    s7_bytes_free(&bytes);
    uint16_t *ids = NULL;
    size_t n = 0;
    CHECK(s7_client_as_read_szl_list(client, &ids, &n) == S7_OK && s7_client_wait_as_completion(client, 5000) == S7_OK);
    CHECK(n > 0);
    free(ids);
    CHECK(s7_client_as_compress(client) == S7_OK && s7_client_wait_as_completion(client, 5000) == S7_OK);
    CHECK(s7_client_as_copy_ram_to_rom(client) == S7_OK && s7_client_wait_as_completion(client, -1) == S7_OK);

    /* the rw callback serves areas that are not registered */
    s7_server_set_rw_area_callback(server, rw, NULL);
    CHECK(s7_client_db_read(client, 9, 100, got, 4) == S7_OK && got[0] == 100 && got[3] == 103);
    CHECK(rw_sender == 0x7F000001u);
    CHECK(s7_client_db_write(client, 9, 0, w, 4) == S7_OK && memcmp(rw_written, w, 4) == 0);
    CHECK(s7_client_db_read(client, 1, 0, got, 1) == S7_ERR_PLC); /* refused by the callback */
    s7_server_set_rw_area_callback(server, NULL, NULL);
    CHECK(s7_client_db_read(client, 1, 0, got, 1) == S7_OK);

    /* a client beyond max_clients is refused */
    CHECK(s7_server_set_max_clients(server, 0) == S7_ERR_ARGUMENT);
    CHECK(s7_server_set_max_clients(server, 1) == S7_OK);
    events.count = 0;
    s7_client *second = s7_client_new();
    CHECK(s7_client_connect(second, &o) != S7_OK);
    s7_client_free(second);
    CHECK(has_event(&events, S7_EVC_CLIENT_NO_ROOM));

    s7_client_free(client);
    s7_server_stop(server);
    CHECK(has_event(&events, S7_EVC_CLIENT_DISCONNECTED) && has_event(&events, S7_EVC_SERVER_STOPPED));
    s7_server_free(server);
    if (failures) fprintf(stderr, "%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
