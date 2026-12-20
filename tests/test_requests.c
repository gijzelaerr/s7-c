/* The request bytes the client sends, byte for byte against python-snap7's S7Protocol
   (tests/data/requests.txt, written by integration/request_vectors.py). Every request carries PDU
   reference 1, like a fresh python-snap7 protocol object. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/protocol.h"

static int failures;

typedef struct {
    const char *name;
    s7_status status;
    s7_bytes bytes;
} vector;

static size_t build(vector *out) {
    size_t n = 0;
    s7_bytes b;
#define ADD(NAME, CALL)                                                                                                \
    do {                                                                                                               \
        b.data = NULL;                                                                                                 \
        b.size = 0;                                                                                                    \
        s7_status st_ = (CALL);                                                                                        \
        out[n].name = NAME;                                                                                            \
        out[n].status = st_;                                                                                           \
        out[n].bytes = b;                                                                                              \
        n++;                                                                                                           \
    } while (0)
    ADD("read_db", s7_encode_read_wl(1, S7_AREA_DB, 7, 100, S7_WL_BYTE, 16, &b));
    ADD("read_mk_bit", s7_encode_read_wl(1, S7_AREA_MK, 0, 13, S7_WL_BIT, 1, &b));
    ADD("read_ct", s7_encode_read_wl(1, S7_AREA_CT, 0, 5, S7_WL_COUNTER, 3, &b));
    ADD("read_tm", s7_encode_read_wl(1, S7_AREA_TM, 0, 9, S7_WL_TIMER, 2, &b));
    const s7_range ranges[3] = {{S7_AREA_DB, 1, 0, 4}, {S7_AREA_MK, 0, 10, 2}, {S7_AREA_PE, 0, 3, 1}};
    ADD("multi_read", s7_encode_multi_read(1, ranges, 3, &b));
    ADD("write_db", s7_encode_write_wl(1, S7_AREA_DB, 3, 4, S7_WL_BYTE, (const uint8_t *)"\x01\x02\x03", 3, &b));
    ADD("write_bit", s7_encode_write_wl(1, S7_AREA_MK, 0, 17, S7_WL_BIT, (const uint8_t *)"\x01", 1, &b));
    ADD("write_ct",
        s7_encode_write_wl(1, S7_AREA_CT, 0, 2, S7_WL_COUNTER, (const uint8_t *)"\x00\x12\x00\x34", 4, &b));
    const s7_setup setup = {1, 1, 480};
    ADD("setup", s7_encode_setup_communication(1, &setup, &b));
    ADD("stop", s7_encode_plc_stop(1, &b));
    ADD("hot_start", s7_encode_plc_hot_start(1, &b));
    ADD("cold_start", s7_encode_plc_cold_start(1, &b));
    ADD("compress", s7_encode_compress(1, &b));
    ADD("copy_ram_to_rom", s7_encode_copy_ram_to_rom(1, &b));
    ADD("start_upload", s7_encode_start_upload(1, S7_BLOCK_DB, 12, &b));
    ADD("upload", s7_encode_upload(1, 7, &b));
    ADD("end_upload", s7_encode_end_upload(1, 7, &b));
    /* bytes(range(36)) + 20 bytes: not a block with a header the client reads, so MC7 = 56 - 36. */
    ADD("download", s7_encode_request_download(1, S7_BLOCK_DB, 3, 56, 20, &b));
    ADD("download_fragment", s7_encode_download_fragment(5, false, (const uint8_t *)"\xaa\xbb", 2, &b));
    ADD("download_fragment_last", s7_encode_download_fragment(5, true, (const uint8_t *)"\xcc", 1, &b));
    ADD("download_ended", s7_encode_download_ended(5, &b));
    ADD("delete", s7_encode_delete_block(1, S7_BLOCK_DB, 42, &b));
    ADD("list_blocks", s7_encode_list_blocks(1, &b));
    ADD("list_blocks_of_type", s7_encode_list_blocks_of_type(1, S7_BLOCK_DB, &b));
    ADD("block_info", s7_encode_block_info(1, S7_BLOCK_FB, 1234, &b));
    ADD("read_szl", s7_encode_read_szl(1, 0x0424, 0, &b));
    ADD("szl_followup", s7_encode_userdata_next(1, 4, 1, 9, &b));
    ADD("get_clock", s7_encode_read_clock(1, &b));
    const s7_datetime when = {2024, 2, 29, 13, 14, 15, 160, 5};
    uint8_t clock[10];
    if (s7_encode_plc_datetime(&when, clock) != S7_OK) failures++;
    ADD("set_clock", s7_encode_set_clock(1, clock, &b));
    const uint8_t password[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    ADD("set_password", s7_encode_set_password(1, password, &b));
    ADD("clear_password", s7_encode_clear_password(1, &b));
#undef ADD
    return n;
}

/* Where s7-c deliberately sends other bytes than python-snap7: the delete PI service follows Snap7 and
   s7-lean ("0A" + block number + "B"). python-snap7 writes the block type as two hex digits of its
   code ("41") and filesystem "P", and has no parameter-block length. */
static const struct {
    const char *name;
    const char *hex;
} deviations[] = {
    {"delete", "320100000001001a000028000000000000fd000a01003041303030343242055f44454c45"},
};

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "tests/data/requests.txt";
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    vector vectors[64];
    size_t count = build(vectors);
    size_t checked = 0;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char *space = strchr(line, ' ');
        if (!space) continue;
        *space = '\0';
        char *hex = space + 1;
        hex[strcspn(hex, "\r\n")] = '\0';
        const vector *v = NULL;
        for (size_t i = 0; i < count; i++)
            if (strcmp(vectors[i].name, line) == 0) v = &vectors[i];
        if (!v) {
            fprintf(stderr, "%s: no C request\n", line);
            failures++;
            continue;
        }
        const char *want = hex;
        for (size_t i = 0; i < sizeof deviations / sizeof deviations[0]; i++)
            if (strcmp(deviations[i].name, line) == 0) {
                if (strcmp(deviations[i].hex, hex) == 0) {
                    fprintf(stderr, "%s: python-snap7 now sends the s7-c bytes; drop the deviation\n", line);
                    failures++;
                }
                want = deviations[i].hex;
            }
        char mine[1024] = "";
        if (v->status == S7_OK && v->bytes.size * 2 < sizeof mine)
            for (size_t i = 0; i < v->bytes.size; i++) snprintf(mine + 2 * i, 3, "%02x", v->bytes.data[i]);
        if (v->status != S7_OK || strcmp(mine, want) != 0) {
            fprintf(stderr, "%s: expected %s\n%*s  s7-c     %s (%s)\n", line, want, (int)strlen(line), "", mine,
                    s7_status_string(v->status));
            failures++;
        }
        checked++;
    }
    fclose(f);
    for (size_t i = 0; i < count; i++) s7_bytes_free(&vectors[i].bytes);
    if (checked != count) {
        fprintf(stderr, "checked %zu of %zu requests\n", checked, count);
        failures++;
    }
    if (failures) return 1;
    printf("%zu requests match python-snap7 (with %zu documented deviation(s))\n", checked, sizeof deviations / sizeof deviations[0]);
    return 0;
}
