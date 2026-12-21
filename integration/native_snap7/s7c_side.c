/* The s7-c side of the native Snap7 compatibility check (integration/snap7_compat.py): s7-c's client run against
   any server, its server emulator and its partner. Each operation is reported with its result; "OK" means it
   succeeded and the bytes read back are the ones written. */
#include <s7/client.h>
#include <s7/server_io.h>
#include <s7/partner_io.h>
#include <s7/tags.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef void (*report_fn)(const char *op, const char *result);
static char buf[256];
static const char *st(s7_status s, s7_client *c) {
    if (s == S7_OK) return "OK";
    snprintf(buf, sizeof buf, "FAIL %s (plc 0x%04x)", s7_status_string(s), c ? s7_client_last_plc_error(c) : 0);
    return buf;
}
#define R(op, expr) do { s7_status _s = (expr); report(op, st(_s, c)); } while (0)
#define RV(op, expr, ok) do { s7_status _s = (expr); report(op, _s == S7_OK ? ((ok) ? "OK" : "OK but data differs") : st(_s, c)); } while (0)

static void make_block(uint8_t *b) { /* 36-byte compact header, 16 bytes MC7, 56-byte footer: 108 bytes */
    memset(b, 0, 108); b[0] = 0x70; b[1] = 0x70; b[2] = 1; b[3] = 1; b[4] = 5; b[5] = 0x0A; b[7] = 1;
    b[11] = 108; b[35] = 16; for (int i = 0; i < 16; i++) b[36 + i] = (uint8_t)(0xA0 + i); b[36 + 16 + 44] = 0x11;
}
void s7c_client_suite(uint16_t port, report_fn report) {
    s7_connect_options o; s7_connect_options_init(&o);
    o.host = "127.0.0.1"; o.port = port; o.rack = 0; o.slot = 2;
    s7_client *c = s7_client_new();
    R("connect", s7_client_connect(c, &o));
    if (!s7_client_connected(c)) { s7_client_free(c); return; }
    snprintf(buf, sizeof buf, "OK (%u)", s7_client_pdu_length(c)); report("negotiated PDU", buf);
    uint8_t w[400], r[400], big[1200], bigr[1200];
    for (int i = 0; i < 400; i++) w[i] = (uint8_t)(i * 7 + 3);
    for (int i = 0; i < 1200; i++) big[i] = (uint8_t)(i * 13 + 1);
    s7_status s;
    s = s7_client_db_write(c, 1, 10, w, 16); s = s ? s : s7_client_db_read(c, 1, 10, r, 16);
    RV("db_write+db_read", s, !memcmp(w, r, 16));
    s = s7_client_db_write(c, 1, 1000, big, 1000); s = s ? s : s7_client_db_read(c, 1, 1000, bigr, 1000);
    RV("db read/write 1000 B (PDU split)", s, !memcmp(big, bigr, 1000));
    s = s7_client_eb_write(c, 0, w, 8); s = s ? s : s7_client_eb_read(c, 0, r, 8);
    RV("eb (inputs) write+read", s, !memcmp(w, r, 8));
    s = s7_client_ab_write(c, 0, w, 8); s = s ? s : s7_client_ab_read(c, 0, r, 8);
    RV("ab (outputs) write+read", s, !memcmp(w, r, 8));
    s = s7_client_mb_write(c, 4, w, 8); s = s ? s : s7_client_mb_read(c, 4, r, 8);
    RV("mb (markers) write+read", s, !memcmp(w, r, 8));
    s = s7_client_tm_write(c, 2, 3, w); s = s ? s : s7_client_tm_read(c, 2, 3, r);
    RV("tm (timers) write+read", s, !memcmp(w, r, 6));
    s = s7_client_ct_write(c, 2, 3, w); s = s ? s : s7_client_ct_read(c, 2, 3, r);
    RV("ct (counters) write+read", s, !memcmp(w, r, 6));
    uint8_t one = 1, bit = 0;
    s = s7_client_write_area(c, S7_AREA_DB, 2, 3 * 8 + 5, S7_WL_BIT, &one, 1);
    s = s ? s : s7_client_read_area(c, S7_AREA_DB, 2, 3 * 8 + 5, S7_WL_BIT, 1, &bit, 1);
    s = s ? s : s7_client_db_read(c, 2, 3, r, 1);
    RV("bit write+read (DB2.DBX3.5)", s, bit == 1 && r[0] == 0x20);
    s = s7_client_write_area(c, S7_AREA_DB, 2, 8, S7_WL_WORD, w, 4); s = s ? s : s7_client_read_area(c, S7_AREA_DB, 2, 8, S7_WL_WORD, 2, r, 4);
    RV("read/write_area WORD", s, !memcmp(w, r, 4));
    uint8_t m1[4], m2[6], m3[4];
    s7_multi_item items[3] = {{S7_AREA_DB, 1, 10, 4, m1}, {S7_AREA_MK, 0, 4, 6, m2}, {S7_AREA_TM, 0, 2, 2, m3}};
    s = s7_client_read_multi(c, items, 3);
    RV("read_multi (DB, MK, TM)", s, !memcmp(m1, w, 4) && !memcmp(m2, w, 6) && !memcmp(m3, w, 4));
    uint8_t x1[2] = {0xAA, 0xBB}, x2[2] = {0xCC, 0xDD};
    s7_multi_item wi[2] = {{S7_AREA_DB, 2, 20, 2, x1}, {S7_AREA_MK, 0, 40, 2, x2}};
    s = s7_client_write_multi(c, wi, 2);
    s = s ? s : s7_client_db_read(c, 2, 20, r, 2);
    s = s ? s : s7_client_mb_read(c, 40, r + 2, 2);
    RV("write_multi (DB, MK)", s, r[0] == 0xAA && r[1] == 0xBB && r[2] == 0xCC && r[3] == 0xDD);
    s7_tag tag; s7_tag_dialect d;
    const char *t = "DB2.DBW30:INT";
    s = s7_parse_tag(t, strlen(t), false, &tag, &d);
    s7_value v; memset(&v, 0, sizeof v); v.kind = S7_VALUE_SIGNED; v.i = -1234;
    s = s ? s : s7_client_write_tag(c, &tag, &v, 1);
    s7_value *vals = NULL; size_t nv = 0;
    s = s ? s : s7_client_read_tag(c, &tag, &vals, &nv);
    RV("write_tag+read_tag (DB2.DBW30 INT)", s, nv == 1 && vals[0].i == -1234);
    if (vals) s7_values_free(vals, nv);
    s7_bytes b = {0};
    s = s7_client_db_get(c, 2, 0, &b);
    snprintf(buf, sizeof buf, "OK (%zu bytes)", b.size); report("db_get (size from block info)", s ? st(s, c) : buf); s7_bytes_free(&b);
    s = s7_client_db_fill(c, 2, 0x5A, 64); s = s ? s : s7_client_db_read(c, 2, 63, r, 1);
    RV("db_fill (64 B)", s, r[0] == 0x5A);
    uint16_t *ids = NULL; size_t nid = 0;
    s = s7_client_read_szl_list(c, &ids, &nid);
    snprintf(buf, sizeof buf, "OK (%zu ids)", nid); report("read_szl_list", s ? st(s, c) : buf); free(ids);
    s = s7_client_read_szl(c, 0x0011, 0, &b);
    snprintf(buf, sizeof buf, "OK (%zu bytes)", b.size); report("read_szl 0x0011", s ? st(s, c) : buf); s7_bytes_free(&b);
    s = s7_client_read_szl(c, 0x0424, 0, &b);
    snprintf(buf, sizeof buf, "OK (%zu bytes)", b.size); report("read_szl 0x0424", s ? st(s, c) : buf); s7_bytes_free(&b);
    s7_cpu_info ci; R("get_cpu_info", s7_client_get_cpu_info(c, &ci));
    s7_cpu_status cs; R("get_cpu_state", s7_client_get_cpu_state(c, &cs));
    s7_cp_info cp; R("get_cp_info", s7_client_get_cp_info(c, &cp));
    s7_order_code oc; R("get_order_code", s7_client_get_order_code(c, &oc));
    s7_protection pr; R("get_protection", s7_client_get_protection(c, &pr));
    s7_diag_entry *de = NULL; size_t nde = 0;
    R("read_diagnostic_buffer", s7_client_read_diagnostic_buffer(c, &de, &nde)); free(de);
    s7_datetime dt; R("get_plc_datetime", s7_client_get_plc_datetime(c, &dt));
    s7_datetime nd = {2026, 12, 21, 8, 30, 15, 250, 2};
    R("set_plc_datetime", s7_client_set_plc_datetime(c, &nd));
    R("set_plc_system_datetime", s7_client_set_plc_system_datetime(c));
    s7_block_counts bc; R("list_blocks", s7_client_list_blocks(c, &bc));
    s7_block_entry *be = NULL; size_t nbe = 0;
    s = s7_client_list_blocks_of_type(c, S7_BLOCK_DB, &be, &nbe);
    snprintf(buf, sizeof buf, "OK (%zu DBs)", nbe); report("list_blocks_of_type DB", s ? st(s, c) : buf); free(be);
    s7_block_info bi; R("get_block_info DB1", s7_client_get_block_info(c, S7_BLOCK_DB, 1, &bi));
    s7_bytes full = {0};
    R("full_upload DB1", s7_client_full_upload(c, S7_BLOCK_DB, 1, &full));
    R("upload DB1", s7_client_upload(c, S7_BLOCK_DB, 1, &b)); s7_bytes_free(&b);
    if (full.size) R("download DB1 (as uploaded)", s7_client_download(c, S7_BLOCK_DB, 1, full.data, full.size));
    else report("download DB1 (as uploaded)", "skipped (no upload)");
    s7_bytes_free(&full);
    { uint8_t blk[108]; make_block(blk); R("download synthetic DB1 (hdr+16 B MC7+footer)", s7_client_download(c, S7_BLOCK_DB, 1, blk, sizeof blk)); }
    R("set_session_password", s7_client_set_session_password(c, "secret"));
    R("clear_session_password", s7_client_clear_session_password(c));
    static const uint8_t pdu[] = {0x32, 1, 0, 0, 0, 1, 0, 14, 0, 0, 4, 1, 0x12, 10, 0x10, 2, 0, 4, 0, 1, 0x84, 0, 0, 0};
    s = s7_client_exchange(c, pdu, sizeof pdu, &b);
    snprintf(buf, sizeof buf, "OK (%zu-byte reply)", b.size); report("exchange (raw read PDU)", s ? st(s, c) : buf); s7_bytes_free(&b);
    R("compress", s7_client_compress(c));
    R("copy_ram_to_rom", s7_client_copy_ram_to_rom(c));
    R("plc_stop", s7_client_plc_stop(c));
    s = s7_client_get_cpu_state(c, &cs); report("  state after stop", s ? st(s, c) : (cs == S7_CPU_STATUS_STOP ? "STOP" : "not STOP"));
    R("plc_hot_start", s7_client_plc_hot_start(c));
    R("plc_cold_start", s7_client_plc_cold_start(c));
    s = s7_client_get_cpu_state(c, &cs); report("  state after start", s ? st(s, c) : (cs == S7_CPU_STATUS_RUN ? "RUN" : "not RUN"));
    R("delete DB3", s7_client_delete(c, S7_BLOCK_DB, 3));
    s7_client_free(c);
    /* connection types and an explicit TSAP */
    const char *names[] = {"connect as OP", "connect as BASIC"};
    for (unsigned k = 0; k < 2; k++) {
        s7_connect_options_init(&o); o.host = "127.0.0.1"; o.port = port; o.connection_type = k + 2;
        c = s7_client_new(); R(names[k], s7_client_connect(c, &o)); s7_client_free(c);
    }
    s7_connect_options_init(&o); o.host = "127.0.0.1"; o.port = port; o.local_tsap = 0x1000; o.remote_tsap = 0x0301;
    c = s7_client_new(); R("connect with TSAPs 1000/0301", s7_client_connect(c, &o)); s7_client_free(c);
}

static s7_server *server;
uint16_t s7c_server_start(void) {
    server = s7_server_new();
    static uint8_t db1[2048], db2[64], db3[16], pe[64], pa[64], mk[256], tm[128], ct[128];
    for (int i = 0; i < 2048; i++) db1[i] = (uint8_t)i;
    s7_server_register_area(server, S7_AREA_DB, 1, db1, sizeof db1, false);
    s7_server_register_area(server, S7_AREA_DB, 2, db2, sizeof db2, false);
    s7_server_register_area(server, S7_AREA_DB, 3, db3, sizeof db3, false);
    s7_server_register_area(server, S7_AREA_PE, 0, pe, sizeof pe, false);
    s7_server_register_area(server, S7_AREA_PA, 0, pa, sizeof pa, false);
    s7_server_register_area(server, S7_AREA_MK, 0, mk, sizeof mk, false);
    s7_server_register_area(server, S7_AREA_TM, 0, tm, sizeof tm, false);
    s7_server_register_area(server, S7_AREA_CT, 0, ct, sizeof ct, false);
    uint16_t p = 0;
    if (s7_server_start(server, "127.0.0.1", 0, &p) != S7_OK) return 0;
    return p;
}
void s7c_server_stop(void) { s7_server_free(server); }

/* Partner: s7-c side. */
static s7_partner *partner;
int s7c_partner_start(int active, uint16_t port, uint16_t loc, uint16_t rem) {
    s7_partner_options po; s7_partner_options_init(&po);
    po.port = port; po.local_tsap = loc; po.remote_tsap = rem; po.timeout_ms = 3000;
    partner = s7_partner_new(active != 0, &po);
    return s7_partner_start(partner, "127.0.0.1", "127.0.0.1") == S7_OK;
}
int s7c_partner_wait(void) { return s7_partner_wait_connected(partner, 5000) == S7_OK; }
int s7c_partner_send(uint32_t rid, const uint8_t *d, size_t n) { return s7_partner_b_send(partner, rid, d, n) == S7_OK; }
long s7c_partner_recv(uint32_t *rid, uint8_t *out, size_t cap) {
    s7_partner_data pd; memset(&pd, 0, sizeof pd);
    if (s7_partner_b_recv(partner, 5000, &pd) != S7_OK) return -1;
    size_t n = pd.items[0].size < cap ? pd.items[0].size : cap;
    memcpy(out, pd.items[0].data, n); *rid = pd.r_id; s7_partner_data_free(&pd); return (long)n;
}
void s7c_partner_stop(void) { s7_partner_free(partner); partner = NULL; }

/* Block info of a block without a PLC, in the text snap7_pg_block_info writes for Snap7 (dates in UTC). */
static void date_text(const uint8_t *d, char *out) {
    long days = (long)((unsigned)d[4] << 8 | d[5]); /* days since 1984-01-01 */
    long z = days + 5113 + 719468; /* civil_from_days, after 1970-01-01 */
    long era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    long day = doy - (153 * mp + 2) / 5 + 1, month = mp < 10 ? mp + 3 : mp - 9;
    sprintf(out, "%04ld/%02ld/%02ld", y + (month <= 2), month, day);
}
int s7c_pg_block_info(const uint8_t *block, size_t size, char *out, size_t n) {
    s7_block_info i;
    s7_status s = s7_decode_pg_block_info(block, size, &i);
    if (s != S7_OK) { snprintf(out, n, "refused"); return 0; }
    char code[16], intf[16];
    date_text(i.code_date, code); date_text(i.interface_date, intf);
    snprintf(out, n, "type %u num %u lang %u flags %u mc7 %u load %u local %u sbb %u sum %u ver %u code %s intf %s "
             "author '%s' family '%s' header '%s'", i.block_type, i.number, i.language, i.flags, i.mc7_size,
             (unsigned)i.load_size, i.local_data_size, i.sbb_size, i.checksum, i.version, code, intf, i.author, i.family,
             i.header);
    return 1;
}
