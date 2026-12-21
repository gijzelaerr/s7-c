/* The client against python-snap7's server emulator (integration/emulator.py), at S7_EMULATOR=host:port.
   Without S7_EMULATOR the test is skipped (exit 77, CTest's SKIP_RETURN_CODE). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/client.h"
#include "s7/logo_client.h"
#include "s7/typed.h"

static int failures;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

#define OK(expr)                                                                                                       \
    do {                                                                                                               \
        s7_status st_ = (expr);                                                                                        \
        if (st_ != S7_OK) {                                                                                            \
            fprintf(stderr, "%s:%d: %s failed: %s\n", __FILE__, __LINE__, #expr, s7_status_string(st_));               \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

static s7_client *connect_to(const s7_connect_options *o) {
    s7_client *c = s7_client_new();
    if (!c) exit(1);
    s7_status st = s7_client_connect(c, o);
    if (st != S7_OK) {
        fprintf(stderr, "connect failed: %s\n", s7_status_string(st));
        exit(1);
    }
    return c;
}

static void test_memory(s7_client *c) {
    /* DB1 holds bytes(range(256)) * 4: 1024 bytes are more than one PDU. */
    uint8_t db1[1024];
    OK(s7_client_db_read(c, 1, 0, db1, sizeof db1));
    for (size_t i = 0; i < sizeof db1; i++)
        if (db1[i] != (uint8_t)i) {
            CHECK(db1[i] == (uint8_t)i);
            break;
        }
    /* Write and read back 64 KiB of DB2 in chunks. */
    uint8_t *big = malloc(65536), *back = malloc(65536);
    for (size_t i = 0; i < 65536; i++) big[i] = (uint8_t)(i * 7 + 3);
    OK(s7_client_db_write(c, 2, 0, big, 65536));
    OK(s7_client_db_read(c, 2, 0, back, 65536));
    CHECK(memcmp(big, back, 65536) == 0);
    free(big);
    free(back);
    /* A read beyond the area is refused and keeps the connection. */
    uint8_t small[8];
    CHECK(s7_client_db_read(c, 3, 98, small, 8) != S7_OK);
    CHECK(s7_client_connected(c));
    /* Markers, inputs, outputs. */
    const uint8_t pattern[4] = {0xde, 0xad, 0xbe, 0xef};
    OK(s7_client_mb_write(c, 10, pattern, 4));
    OK(s7_client_mb_read(c, 10, small, 4));
    CHECK(memcmp(small, pattern, 4) == 0);
    OK(s7_client_eb_write(c, 0, pattern, 2));
    OK(s7_client_eb_read(c, 0, small, 2));
    CHECK(memcmp(small, pattern, 2) == 0);
    OK(s7_client_ab_write(c, 5, pattern + 2, 2));
    OK(s7_client_ab_read(c, 5, small, 2));
    CHECK(memcmp(small, pattern + 2, 2) == 0);
    /* Bits: M20.3. */
    uint8_t bit = 1;
    OK(s7_client_write_area(c, S7_AREA_MK, 0, 20 * 8 + 3, S7_WL_BIT, &bit, 1));
    bit = 0;
    OK(s7_client_read_area(c, S7_AREA_MK, 0, 20 * 8 + 3, S7_WL_BIT, 1, &bit, 1));
    CHECK(bit == 1);
    OK(s7_client_mb_read(c, 20, small, 1));
    CHECK(small[0] == 0x08);
    /* Counters and timers are addressed by element. */
    const uint8_t words[6] = {0x00, 0x12, 0x00, 0x34, 0x00, 0x56};
    uint8_t got[6];
    OK(s7_client_ct_write(c, 3, 3, words));
    OK(s7_client_ct_read(c, 3, 3, got));
    CHECK(memcmp(got, words, 6) == 0);
    OK(s7_client_tm_write(c, 1, 2, words));
    OK(s7_client_tm_read(c, 1, 2, got));
    CHECK(memcmp(got, words, 4) == 0);
}

static void test_multi(s7_client *c) {
    uint8_t a[4], b[3], m[4], ct[4], d[2];
    s7_multi_item items[5] = {
        {S7_AREA_DB, 1, 10, 4, a}, {S7_AREA_DB, 1, 16, 3, b}, {S7_AREA_MK, 0, 10, 4, m},
        {S7_AREA_CT, 0, 3, 2, ct}, {S7_AREA_DB, 1, 600, 2, d},
    };
    OK(s7_client_read_multi(c, items, 5));
    CHECK(a[0] == 10 && a[3] == 13);
    CHECK(b[0] == 16 && b[2] == 18);
    CHECK(m[0] == 0xde && m[3] == 0xef);
    CHECK(ct[1] == 0x12 && ct[3] == 0x34);
    CHECK(d[0] == (uint8_t)600 && d[1] == (uint8_t)601);
    uint8_t w1[2] = {1, 2}, w2[3] = {3, 4, 5};
    s7_multi_item writes[2] = {{S7_AREA_DB, 3, 0, 2, w1}, {S7_AREA_MK, 0, 40, 3, w2}};
    OK(s7_client_write_multi(c, writes, 2));
    uint8_t r1[2], r2[3];
    s7_multi_item reads[2] = {{S7_AREA_DB, 3, 0, 2, r1}, {S7_AREA_MK, 0, 40, 3, r2}};
    OK(s7_client_read_multi(c, reads, 2));
    CHECK(memcmp(r1, w1, 2) == 0 && memcmp(r2, w2, 3) == 0);
}

static void test_tags(s7_client *c) {
    s7_tag tag;
    s7_tag_dialect dialect;
    const char *text = "DB3.DBW10:INT";
    OK(s7_parse_tag(text, strlen(text), false, &tag, &dialect));
    s7_value v = {0};
    v.kind = S7_VALUE_SIGNED;
    v.i = -1234;
    OK(s7_client_write_tag(c, &tag, &v, 1));
    s7_value *values = NULL;
    size_t count = 0;
    OK(s7_client_read_tag(c, &tag, &values, &count));
    CHECK(count == 1 && values && values[0].i == -1234);
    s7_values_free(values, count);
    const char *bit_text = "%DB3.DBX12.5:BOOL";
    OK(s7_parse_tag(bit_text, strlen(bit_text), false, &tag, &dialect));
    uint8_t before = 0x41;
    OK(s7_client_db_write(c, 3, 12, &before, 1));
    v.kind = S7_VALUE_BOOL;
    v.b = true;
    OK(s7_client_write_tag(c, &tag, &v, 1));
    uint8_t after = 0;
    OK(s7_client_db_read(c, 3, 12, &after, 1));
    CHECK(after == 0x61);
}

static void test_system(s7_client *c) {
    s7_cpu_status state;
    OK(s7_client_get_cpu_state(c, &state));
    CHECK(state == S7_CPU_STATUS_RUN);
    OK(s7_client_plc_stop(c));
    OK(s7_client_get_cpu_state(c, &state));
    CHECK(state == S7_CPU_STATUS_STOP);
    OK(s7_client_plc_cold_start(c));
    OK(s7_client_get_cpu_state(c, &state));
    CHECK(state == S7_CPU_STATUS_RUN);
    OK(s7_client_plc_stop(c));
    OK(s7_client_plc_hot_start(c));
    OK(s7_client_get_cpu_state(c, &state));
    CHECK(state == S7_CPU_STATUS_RUN);

    uint16_t *ids = NULL;
    size_t n = 0;
    OK(s7_client_read_szl_list(c, &ids, &n));
    /* the IDs after the partial-list header, the diagnostic buffer among them */
    bool diagnostic_listed = false;
    for (size_t i = 0; i < n; i++)
        if (ids[i] == 0x00A0) diagnostic_listed = true;
    CHECK(n == 7 && ids[0] == 0x0000 && diagnostic_listed);
    free(ids);
    s7_diag_entry *entries = NULL;
    size_t entry_count = 0;
    OK(s7_client_read_diagnostic_buffer(c, &entries, &entry_count));
    CHECK(entry_count == 1 && entries[0].event_id == 0x4302);
    free(entries);
    s7_cpu_info cpu;
    OK(s7_client_get_cpu_info(c, &cpu));
    CHECK(cpu.module_type_name[0] != '\0');
    s7_order_code order;
    OK(s7_client_get_order_code(c, &order));
    CHECK(strncmp(order.code, "6ES7", 4) == 0);
    s7_cp_info cp;
    OK(s7_client_get_cp_info(c, &cp));
    CHECK(cp.max_pdu_length > 0);
    s7_protection protection;
    OK(s7_client_get_protection(c, &protection));

    s7_datetime now;
    OK(s7_client_get_plc_datetime(c, &now));
    CHECK(now.year >= 2024 && now.month >= 1 && now.month <= 12);
    OK(s7_client_set_plc_system_datetime(c));
    OK(s7_client_set_session_password(c, "secret"));
    OK(s7_client_clear_session_password(c));
    OK(s7_client_compress(c));
    OK(s7_client_copy_ram_to_rom(c));
}

static void test_blocks(s7_client *c) {
    s7_block_counts counts;
    OK(s7_client_list_blocks(c, &counts));
    CHECK(counts.db >= 3);
    s7_block_entry *entries = NULL;
    size_t n = 0;
    OK(s7_client_list_blocks_of_type(c, S7_BLOCK_DB, &entries, &n));
    bool found = false;
    for (size_t i = 0; i < n; i++)
        if (entries[i].number == 1) found = true;
    CHECK(found);
    free(entries);
    s7_block_info info;
    OK(s7_client_get_block_info(c, S7_BLOCK_DB, 1, &info));
    CHECK(info.number == 1);

    s7_bytes full = {0}, code = {0};
    OK(s7_client_full_upload(c, S7_BLOCK_DB, 1, &full));
    OK(s7_client_upload(c, S7_BLOCK_DB, 1, &code));
    /* compact header, the DB bytes as MC7 code, the 56-byte footer; upload returns the MC7 code */
    CHECK(full.size == 36 + code.size + 56);
    CHECK((size_t)(full.data[34] << 8 | full.data[35]) == code.size);
    CHECK(memcmp(full.data + 36, code.data, code.size) == 0);
    /* The uploaded block is larger than its DB and downloads back: the DB gets its MC7 code. */
    uint8_t zeros[16] = {0};
    OK(s7_client_db_write(c, 1, 0, zeros, sizeof zeros));
    OK(s7_client_download(c, S7_BLOCK_DB, 1, full.data, full.size));
    s7_bytes again = {0};
    OK(s7_client_upload(c, S7_BLOCK_DB, 1, &again));
    CHECK(again.size == code.size && memcmp(again.data, code.data, code.size) == 0);
    s7_bytes_free(&again);
    s7_bytes_free(&full);
    s7_bytes_free(&code);

    /* Download a 56-byte block (36-byte header, 20 bytes of code) into DB3 (100 bytes registered). */
    uint8_t block[56];
    memset(block, 0, sizeof block);
    for (size_t i = 36; i < sizeof block; i++) block[i] = (uint8_t)(0xa0 + i);
    OK(s7_client_download(c, S7_BLOCK_DB, 3, block, sizeof block));
    /* python-snap7's emulator stores the whole block, header included, at the start of the DB. */
    uint8_t back[sizeof block];
    OK(s7_client_db_read(c, 3, 0, back, sizeof back));
    CHECK(memcmp(back, block, sizeof block) == 0);

    s7_bytes db = {0};
    OK(s7_client_db_get(c, 1, 0, &db));
    CHECK(db.size > 0 && db.data[5] == 5);
    s7_bytes_free(&db);
    OK(s7_client_db_fill(c, 3, 0x5a, 100));
    uint8_t filled[100];
    OK(s7_client_db_read(c, 3, 0, filled, 100));
    CHECK(filled[0] == 0x5a && filled[99] == 0x5a);
    /* The emulator acknowledges a delete and keeps its areas. */
    OK(s7_client_delete(c, S7_BLOCK_DB, 3));
}

static void test_typed(s7_client *c) {
    /* DB3 offsets 20-91 are free in the other tests. */
    uint8_t zero[72] = {0};
    OK(s7_client_db_write(c, 3, 20, zero, sizeof zero));
    OK(s7_client_db_write_bool(c, 3, 20, 5, true));
    OK(s7_client_db_write_bool(c, 3, 20, 1, true));
    OK(s7_client_db_write_bool(c, 3, 20, 5, false));
    uint8_t b = 0;
    bool flag = false;
    OK(s7_client_db_read_byte(c, 3, 20, &b));
    CHECK(b == 0x02);
    OK(s7_client_db_read_bool(c, 3, 20, 1, &flag));
    CHECK(flag);
    CHECK(s7_client_db_read_bool(c, 3, 20, 8, &flag) == S7_ERR_ARGUMENT);
    OK(s7_client_db_write_byte(c, 3, 21, 0xA5));
    OK(s7_client_db_write_int(c, 3, 22, -2));
    OK(s7_client_db_write_uint(c, 3, 24, 65000));
    OK(s7_client_db_write_dint(c, 3, 26, -100000));
    OK(s7_client_db_write_udint(c, 3, 30, 4000000000u));
    OK(s7_client_db_write_real(c, 3, 34, 3.5f));
    OK(s7_client_db_write_lreal(c, 3, 38, -2.25));
    const uint8_t want[25] = {0xA5, 0xFF, 0xFE, 0xFD, 0xE8, 0xFF, 0xFE, 0x79, 0x60, 0xEE, 0x6B, 0x28, 0x00,
                              0x40, 0x60, 0,    0,    0xC0, 0x02, 0,    0,    0,    0,    0,    0};
    uint8_t raw[25];
    OK(s7_client_db_read(c, 3, 21, raw, sizeof raw));
    CHECK(memcmp(raw, want, sizeof want) == 0);
    int16_t i16 = 0;
    uint16_t u16 = 0;
    int32_t i32 = 0;
    uint32_t u32 = 0;
    float f32 = 0;
    double f64 = 0;
    OK(s7_client_db_read_int(c, 3, 22, &i16));
    CHECK(i16 == -2);
    OK(s7_client_db_read_word(c, 3, 24, &u16));
    CHECK(u16 == 65000);
    OK(s7_client_db_read_dint(c, 3, 26, &i32));
    CHECK(i32 == -100000);
    OK(s7_client_db_read_dword(c, 3, 30, &u32));
    CHECK(u32 == 4000000000u);
    OK(s7_client_db_read_real(c, 3, 34, &f32));
    CHECK(f32 == 3.5f);
    OK(s7_client_db_read_lreal(c, 3, 38, &f64));
    CHECK(f64 == -2.25);
    uint8_t text[254];
    size_t length = 0;
    OK(s7_client_db_write_string(c, 3, 46, (const uint8_t *)"hello", 5, 20));
    OK(s7_client_db_read_string(c, 3, 46, text, sizeof text, &length));
    CHECK(length == 5 && memcmp(text, "hello", 5) == 0);
    uint8_t stored[22];
    OK(s7_client_db_read(c, 3, 46, stored, sizeof stored));
    CHECK(stored[0] == 20 && stored[1] == 5 && stored[7] == ' ' && stored[21] == ' ');
    const uint16_t omega[] = {0x03A9, 'm', 'e', 'g', 'a'};
    uint16_t units[16];
    OK(s7_client_db_write_wstring(c, 3, 68, omega, 5, 10));
    OK(s7_client_db_read_wstring(c, 3, 68, units, 16, &length));
    CHECK(length == 5 && memcmp(units, omega, sizeof omega) == 0);
    /* DB1 holds bytes(range(256)) * 4. */
    OK(s7_client_db_read_int(c, 1, 0xFE, &i16));
    CHECK(i16 == -257);
    OK(s7_client_db_read_udint(c, 1, 4, &u32));
    CHECK(u32 == 0x04050607u);
}

static void test_force(s7_client *c) {
    uint8_t b = 0;
    OK(s7_client_ab_write(c, 20, &b, 1));
    OK(s7_client_eb_write(c, 20, &b, 1));
    OK(s7_client_force_bit(c, S7_AREA_PA, 20, 3, true));
    OK(s7_client_force_bit(c, S7_AREA_PA, 20, 0, true));
    OK(s7_client_ab_read(c, 20, &b, 1));
    CHECK(b == 0x09);
    OK(s7_client_cancel_force(c, S7_AREA_PA, 20, 3));
    OK(s7_client_ab_read(c, 20, &b, 1));
    CHECK(b == 0x01);
    OK(s7_client_force_bit(c, S7_AREA_PE, 20, 7, true));
    OK(s7_client_eb_read(c, 20, &b, 1));
    CHECK(b == 0x80);
    CHECK(s7_client_force_bit(c, S7_AREA_DB, 0, 0, true) == S7_ERR_ARGUMENT);
    CHECK(s7_client_force_bit(c, S7_AREA_PA, 0, 8, true) == S7_ERR_ARGUMENT);
    /* The emulator does not serve SZL 0x0025, like an S7-1200/1500: the refusal is an error and the connection
       stays usable. */
    s7_process_image_partition *records = NULL;
    size_t count = 1;
    CHECK(s7_client_read_process_image_partitions(c, &records, &count) == S7_ERR_PLC);
    CHECK(records == NULL && count == 0);
    OK(s7_client_ab_read(c, 20, &b, 1));
    CHECK(b == 0x01);
}

int main(void) {
    const char *target = getenv("S7_EMULATOR");
    if (!target || !*target) {
        fprintf(stderr, "S7_EMULATOR is not set; skipping\n");
        return 77;
    }
    char host[256];
    const char *colon = strrchr(target, ':');
    if (!colon || (size_t)(colon - target) >= sizeof host) return 1;
    memcpy(host, target, (size_t)(colon - target));
    host[colon - target] = '\0';
    s7_connect_options o;
    s7_connect_options_init(&o);
    o.host = host;
    o.port = (uint16_t)atoi(colon + 1);
    o.timeout_ms = 5000;
    s7_client *c = connect_to(&o);
    CHECK(s7_client_pdu_length(c) == 480);
    test_memory(c);
    test_multi(c);
    test_tags(c);
    test_system(c);
    test_blocks(c);
    test_typed(c);
    test_force(c);
    s7_client_disconnect(c);
    CHECK(!s7_client_connected(c));
    /* LOGO! addresses read DB 1 (bytes(range(256)) * 4) over a connection with explicit TSAPs. */
    int32_t value = 0;
    OK(s7_logo_connect(c, host, 0x1000, 0x2000, o.port, 5000));
    OK(s7_logo_read(c, "VW10", &value));
    CHECK(value == 0x0a0b);
    OK(s7_logo_read(c, "V3.1", &value));
    CHECK(value == 1);
    s7_client_disconnect(c);
    CHECK(s7_client_db_read(c, 1, 0, (uint8_t[1]){0}, 1) == S7_ERR_NOT_CONNECTED);
    s7_client_free(c);
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("emulator tests passed\n");
    return 0;
}
