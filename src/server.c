/* The server emulator's protocol core: python-snap7's Server._process_request and _handle_client as
   s7-lean models them (LeanS7/Server.lean, LeanS7/ServerSession.lean). */
#include "s7/server.h"

#include <stdlib.h>
#include <string.h>

#include "buffer.h"

/* The footer an uploaded block ends with: Snap7's TS7BlockFooter (src/core/s7_types.h in davenardella/snap7). */
#define S7_BLOCK_FOOTER_SIZE 56u

/* ---- areas ---- */

void s7_server_core_init(s7_server_core *core, uint8_t cpu) {
    memset(core, 0, sizeof *core);
    core->cpu = cpu;
}

void s7_server_core_free(s7_server_core *core) {
    if (!core) return;
    for (size_t i = 0; i < core->area_count; i++) free(core->areas[i].data);
    free(core->areas);
    core->areas = NULL;
    core->area_count = core->area_capacity = 0;
}

s7_server_area *s7_server_core_area(s7_server_core *core, uint8_t code, uint32_t index) {
    if (!core) return NULL;
    for (size_t i = 0; i < core->area_count; i++)
        if (core->areas[i].code == code && core->areas[i].index == index) return &core->areas[i];
    return NULL;
}

s7_status s7_server_core_register(s7_server_core *core, uint8_t code, uint32_t index, const uint8_t *data, size_t size,
                                  bool read_only) {
    if (!core || (size && !data)) return S7_ERR_ARGUMENT;
    uint8_t *copy = NULL;
    if (size) {
        copy = malloc(size);
        if (!copy) return S7_ERR_NO_MEMORY;
        memcpy(copy, data, size);
    }
    s7_server_area *a = s7_server_core_area(core, code, index);
    if (!a) {
        if (core->area_count == core->area_capacity) {
            size_t cap = core->area_capacity ? core->area_capacity * 2 : 8;
            s7_server_area *grown = realloc(core->areas, cap * sizeof *grown);
            if (!grown) {
                free(copy);
                return S7_ERR_NO_MEMORY;
            }
            core->areas = grown;
            core->area_capacity = cap;
        }
        a = &core->areas[core->area_count++];
        a->code = code;
        a->index = index;
    } else {
        free(a->data);
    }
    a->data = copy;
    a->size = size;
    a->read_only = read_only;
    return S7_OK;
}

s7_status s7_server_core_unregister(s7_server_core *core, uint8_t code, uint32_t index) {
    s7_server_area *a = s7_server_core_area(core, code, index);
    if (!a) return S7_ERR_ARGUMENT;
    free(a->data);
    size_t i = (size_t)(a - core->areas);
    memmove(a, a + 1, (core->area_count - i - 1) * sizeof *a);
    core->area_count--;
    return S7_OK;
}

/* ---- sessions ---- */

typedef enum { PHASE_START_ACK, PHASE_FRAGMENT, PHASE_FINISH } phase;

struct s7_server_session {
    /* upload in progress */
    bool uploading;
    uint32_t upload_block;
    size_t upload_offset;
    /* download in progress */
    bool downloading;
    uint32_t download_block;
    s7_buf download_data;
    int64_t download_max;
    int64_t download_mc7;
    phase download_phase;
    uint16_t download_sequence;
    /* ISO connection */
    bool accepted;
    bool closed;
    uint16_t dst_ref;
    uint8_t tpdu_size;
    bool has_calling, has_called;
    uint8_t calling[255], called[255];
    uint8_t calling_size, called_size;
    s7_buf input;  /* bytes not yet consumed */
    s7_buf pdu;    /* reassembled data frames */
    uint16_t pdu_size;
};

s7_server_session *s7_server_session_new(void) {
    s7_server_session *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s7_buf_init(&s->download_data);
    s7_buf_init(&s->input);
    s7_buf_init(&s->pdu);
    s->tpdu_size = 0x0A;
    return s;
}

void s7_server_session_free(s7_server_session *s) {
    if (!s) return;
    s7_buf_free(&s->download_data);
    s7_buf_free(&s->input);
    s7_buf_free(&s->pdu);
    free(s);
}

uint16_t s7_server_session_pdu_size(const s7_server_session *s) { return s ? s->pdu_size : 0; }

/* ---- helpers ---- */

static uint16_t be16(const uint8_t *p) { return (uint16_t)((unsigned)p[0] << 8 | p[1]); }
static uint8_t at(const uint8_t *p, size_t n, size_t i) { return i < n ? p[i] : 0; }

static void error_reply(s7_buf *b, uint16_t sequence, uint16_t code) {
    static const uint8_t head[] = {0x32, 0x02, 0x00, 0x00};
    s7_buf_append(b, head, 4);
    s7_buf_u16(b, sequence);
    s7_buf_u32(b, 0);
    s7_buf_u16(b, code);
}

static void ack_data(s7_buf *b, uint16_t sequence, const uint8_t *params, size_t pl, const uint8_t *data, size_t dl) {
    static const uint8_t head[] = {0x32, 0x03, 0x00, 0x00};
    s7_buf_append(b, head, 4);
    s7_buf_u16(b, sequence);
    s7_buf_u16(b, (uint16_t)pl);
    s7_buf_u16(b, (uint16_t)dl);
    s7_buf_u16(b, 0);
    s7_buf_append(b, params, pl);
    s7_buf_append(b, data, dl);
}

static bool valid_area(uint8_t code) {
    return code == 0x81 || code == 0x82 || code == 0x83 || code == 0x84 || code == 0x1C || code == 0x1D;
}

typedef struct {
    uint8_t word_length;
    uint16_t count;
    uint16_t db;
    uint8_t area;
    uint32_t start;
    uint8_t bit;
} spec;

static bool parse_spec(const uint8_t *p, size_t n, spec *s) {
    if (n != 12 || !valid_area(p[8])) return false;
    uint32_t address = (uint32_t)p[9] << 16 | (uint32_t)p[10] << 8 | p[11];
    s->word_length = p[3];
    s->count = be16(p + 4);
    s->db = be16(p + 6);
    s->area = p[8];
    s->start = (p[3] == 0x1C || p[3] == 0x1D) ? address * 2 : address / 8;
    s->bit = p[3] == 0x01 ? (uint8_t)(address % 8) : 0;
    return true;
}

static const spec default_spec = {0, 0, 0, 0x84, 0, 0};

static uint64_t byte_count(uint8_t wl, uint64_t count) {
    if (wl == 0x1D || wl == 0x1C || wl == 0x04 || wl == 0x05) return count * 2;
    if (wl == 0x06 || wl == 0x08 || wl == 0x07) return count * 4;
    if (wl == 0x01) return 1;
    return count;
}

static bool hook_before(s7_server_core *core, uint8_t code, uint32_t index) {
    return !core->hooks || !core->hooks->before || core->hooks->before(core->hooks->context, code, index);
}

static bool hooked_rw(const s7_server_core *core) { return core->hooks && core->hooks->rw; }

static uint8_t hook_after(s7_server_core *core, bool write, const spec *s, uint64_t size, uint8_t rc) {
    if (core->hooks && core->hooks->after) {
        s7_server_access a = {write, s->area, s->db, s->start, s->bit, (uint32_t)size, s->word_length, rc};
        core->hooks->after(core->hooks->context, &a);
    }
    return rc;
}

/* _read_from_memory_area: the return code and the bytes. With an rw hook the bytes are in `scratch`, which the
   caller frees. */
static uint8_t read_area(s7_server_core *core, const spec *s, uint64_t count, const uint8_t **data, size_t *size,
                         uint8_t **scratch) {
    *data = NULL;
    *size = 0;
    *scratch = NULL;
    if (!hook_before(core, s->area, s->db)) return 0x0A;
    if (hooked_rw(core)) {
        if (count > 65535) return 0x05;
        uint8_t *buffer = calloc(count ? (size_t)count : 1, 1);
        if (!buffer) return 0x05;
        s7_server_access a = {false, s->area, s->db, s->start, s->bit, (uint32_t)count, s->word_length, 0xFF};
        if (!core->hooks->rw(core->hooks->context, &a, buffer)) {
            free(buffer);
            return 0x0A;
        }
        *scratch = buffer;
        *data = buffer;
        *size = (size_t)count;
        return 0xFF;
    }
    s7_server_area *a = s7_server_core_area(core, s->area, s->db);
    if (!a) return 0x0A;
    if (s->start + count > a->size) return 0x05;
    *data = a->data + s->start;
    *size = (size_t)count;
    return 0xFF;
}

static uint8_t hooked_write(s7_server_core *core, const spec *s, const uint8_t *w, size_t n) {
    s7_server_access a = {true, s->area, s->db, s->start, s->bit, (uint32_t)n, s->word_length, 0xFF};
    uint8_t value = n ? (uint8_t)(w[0] & 1) : 0;
    if (s->word_length == 0x01) {
        if (n == 0) return 0x07;
        a.size = 1;
        w = &value;
    }
    return core->hooks->rw(core->hooks->context, &a, (uint8_t *)(uintptr_t)w) ? 0xFF : 0x0A;
}

static uint8_t write_item(s7_server_core *core, const spec *s, const uint8_t *w, size_t n) {
    if (!hook_before(core, s->area, s->db)) return 0x0A;
    if (hooked_rw(core)) return hooked_write(core, s, w, n);
    s7_server_area *a = s7_server_core_area(core, s->area, s->db);
    if (!a) return 0x0A;
    if (a->read_only) return 0x03;
    if (s->start + (uint64_t)n > a->size) return 0x05;
    if (n) memcpy(a->data + s->start, w, n);
    return 0xFF;
}

static uint8_t write_bit(s7_server_core *core, const spec *s, const uint8_t *w, size_t n) {
    if (!hook_before(core, s->area, s->db)) return 0x0A;
    if (hooked_rw(core)) return hooked_write(core, s, w, n);
    s7_server_area *a = s7_server_core_area(core, s->area, s->db);
    if (!a) return 0x0A;
    if (a->read_only) return 0x03;
    if (n == 0) return 0x07;
    if (s->start >= a->size) return 0x05;
    uint8_t mask = (uint8_t)(1u << s->bit);
    if (w[0] & 1)
        a->data[s->start] |= mask;
    else
        a->data[s->start] &= (uint8_t)~mask;
    return 0xFF;
}

/* _parse_data_section: the data bytes of a write's data section. */
static void section_data(const uint8_t *d, size_t n, const uint8_t **w, size_t *wn) {
    *w = NULL;
    *wn = 0;
    if (n < 4) return;
    uint8_t ts = d[1];
    size_t len = be16(d + 2);
    if (!(ts == 0x00 || ts == 0x03 || ts == 0x06 || ts == 0x07 || ts == 0x09)) len /= 8;
    *w = d + 4;
    *wn = len < n - 4 ? len : n - 4;
}

typedef struct {
    uint8_t pdu_type;
    uint16_t sequence;
    const uint8_t *params;
    size_t pl;
    const uint8_t *data;
    size_t dl;
} request;

static bool parse_request(const uint8_t *p, size_t n, request *r) {
    if (n < 10 || p[0] != 0x32) return false;
    size_t pl = be16(p + 6), dl = be16(p + 8);
    if (n - 10 != pl + dl) return false;
    r->pdu_type = p[1];
    r->sequence = be16(p + 4);
    r->params = p + 10;
    r->pl = pl;
    r->data = p + 10 + pl;
    r->dl = dl;
    return true;
}

/* ---- read and write ---- */

static void handle_read(s7_server_core *core, const request *r, s7_buf *out) {
    const uint8_t *p = r->params;
    size_t pl = r->pl;
    if (pl >= 14 && p[1] > 1) {
        spec specs[255];
        size_t count = 0;
        for (size_t i = 0; i < p[1] && 2 + 12 * (i + 1) <= pl; i++)
            if (parse_spec(p + 2 + 12 * i, 12, &specs[count])) count++;
        s7_buf data;
        s7_buf_init(&data);
        bool too_long = false;
        for (size_t i = 0; i < count && !too_long; i++) {
            const spec *s = &specs[i];
            bool last = i + 1 == count;
            const uint8_t *d;
            size_t dn;
            uint8_t *scratch;
            uint64_t want = byte_count(s->word_length, s->count);
            uint8_t rc = read_area(core, s, want, &d, &dn, &scratch);
            if (rc != 0xFF) {
                uint8_t item[4] = {rc, 0, 0, 0};
                s7_buf_append(&data, item, 4);
            } else if (s->word_length == 0x01) {
                uint8_t item[5] = {0xFF, 0x03, 0x00, 0x01, (uint8_t)(dn ? (d[0] >> s->bit) & 1 : 0)};
                s7_buf_append(&data, item, 5);
                if (!last) s7_buf_u8(&data, 0);
            } else if (dn * 8 > 65535) {
                too_long = true;
            } else {
                s7_buf_u8(&data, 0xFF);
                s7_buf_u8(&data, 0x04);
                s7_buf_u16(&data, (uint16_t)(dn * 8));
                s7_buf_append(&data, d, dn);
                if (!last && dn % 2) s7_buf_u8(&data, 0);
            }
            free(scratch);
            hook_after(core, false, s, want, too_long ? 0x05 : rc);
        }
        if (too_long || data.size > 65535)
            error_reply(out, r->sequence, 0x8000);
        else {
            uint8_t params[2] = {0x04, (uint8_t)count};
            ack_data(out, r->sequence, params, 2, data.data, data.size);
        }
        s7_buf_free(&data);
        return;
    }
    spec s;
    if (pl < 14 || !parse_spec(p + 2, 12, &s)) {
        error_reply(out, r->sequence, 0x8001);
        return;
    }
    const uint8_t *d;
    size_t dn;
    uint8_t *scratch;
    uint64_t want = byte_count(s.word_length, s.count);
    uint8_t rc = read_area(core, &s, want, &d, &dn, &scratch);
    bool is_bit = s.word_length == 0x01;
    uint8_t bit_value;
    if (is_bit && rc == 0xFF && dn) {
        bit_value = (uint8_t)((d[0] >> s.bit) & 1);
        d = &bit_value;
        dn = 1;
    }
    uint8_t ts = rc != 0xFF ? 0x00 : is_bit ? 0x03 : 0x04;
    uint64_t len = is_bit ? dn : (uint64_t)dn * 8;
    if (len > 65535) {
        free(scratch);
        error_reply(out, r->sequence, 0x8000);
        hook_after(core, false, &s, want, 0x05);
        return;
    }
    s7_buf data;
    s7_buf_init(&data);
    s7_buf_u8(&data, rc);
    s7_buf_u8(&data, ts);
    s7_buf_u16(&data, (uint16_t)len);
    s7_buf_append(&data, d, dn);
    free(scratch);
    static const uint8_t params[2] = {0x04, 0x01};
    ack_data(out, r->sequence, params, 2, data.data, data.size);
    s7_buf_free(&data);
    hook_after(core, false, &s, want, rc);
}

static void handle_write(s7_server_core *core, const request *r, s7_buf *out) {
    const uint8_t *p = r->params;
    size_t pl = r->pl;
    if (pl >= 14 && p[1] > 1) {
        uint8_t rcs[255];
        size_t count = 0, offset = 0;
        size_t total = 0;
        while (total < p[1] && 2 + 12 * (total + 1) <= pl) total++;
        for (size_t i = 0; i < total; i++) {
            spec s;
            if (!parse_spec(p + 2 + 12 * i, 12, &s)) s = default_spec;
            bool last = i + 1 == total;
            const uint8_t *d = r->data;
            size_t dn = r->dl;
            if (offset + 4 > dn) {
                rcs[count++] = 0x07;
                continue;
            }
            uint8_t ts = d[offset + 1];
            size_t len = be16(d + offset + 2);
            size_t want = (ts == 0x03 || ts == 0x07 || ts == 0x09) ? len : len / 8;
            size_t avail = dn - offset - 4;
            size_t got = want < avail ? want : avail;
            const uint8_t *w = d + offset + 4;
            offset += 4 + want + (!last && want % 2 ? 1 : 0);
            if (got != want) {
                rcs[count++] = 0x07;
                continue;
            }
            rcs[count] = s.word_length == 0x01 ? write_bit(core, &s, w, got) : write_item(core, &s, w, got);
            hook_after(core, true, &s, got, rcs[count]);
            count++;
        }
        uint8_t params[2] = {0x05, (uint8_t)count};
        ack_data(out, r->sequence, params, 2, rcs, count);
        return;
    }
    spec s;
    if (pl < 14 || !parse_spec(p + 2, 12, &s)) {
        error_reply(out, r->sequence, 0x8001);
        return;
    }
    const uint8_t *w;
    size_t wn;
    section_data(r->data, r->dl, &w, &wn);
    if (wn == 0) {
        error_reply(out, r->sequence, 0x8001);
        return;
    }
    uint8_t rc = s.word_length == 0x01 ? write_bit(core, &s, w, wn) : write_item(core, &s, w, wn);
    static const uint8_t params[2] = {0x05, 0x01};
    ack_data(out, r->sequence, params, 2, &rc, 1);
    hook_after(core, true, &s, wn, rc);
}

static void handle_setup(s7_server_session *session, const request *r, s7_buf *out) {
    unsigned pdu = r->pl >= 8 ? be16(r->params + 6) : 480;
    if (pdu > 480) pdu = 480;
    session->pdu_size = (uint16_t)pdu;
    uint8_t params[8] = {0xF0, 0x00, 0x00, 0x01, 0x00, 0x01, (uint8_t)(pdu >> 8), (uint8_t)pdu};
    ack_data(out, r->sequence, params, 8, NULL, 0);
}

/* ---- USER_DATA ---- */

static uint8_t to_bcd(uint64_t n) { return (uint8_t)(n / 10 * 16 + n % 10); }

static bool from_bcd(uint8_t b, unsigned *v) {
    if (b >> 4 > 9 || (b & 15) > 9) return false;
    *v = (unsigned)(b >> 4) * 10 + (b & 15);
    return true;
}

static bool leap(unsigned y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }

static unsigned days_in_month(unsigned y, unsigned m) {
    if (m == 2) return leap(y) ? 29 : 28;
    return (m == 4 || m == 6 || m == 9 || m == 11) ? 30 : 31;
}

static bool clock_valid(const uint8_t *b, size_t n) {
    if (n != 10) return false;
    if (b[0] != 0 || (b[1] != 0x19 && b[1] != 0x20) || b[9] >> 4 > 9 || (b[9] & 15) < 1 || (b[9] & 15) > 7) return false;
    unsigned ms, y, mo, d, h, mi, s;
    if (!from_bcd(b[8], &ms) || !from_bcd(b[2], &y) || !from_bcd(b[3], &mo) || !from_bcd(b[4], &d) ||
        !from_bcd(b[5], &h) || !from_bcd(b[6], &mi) || !from_bcd(b[7], &s))
        return false;
    unsigned year = y < 90 ? 2000 + y : 1900 + y;
    return mo >= 1 && mo <= 12 && d >= 1 && d <= days_in_month(year, mo) && h <= 23 && mi <= 59 && s <= 59;
}

static void place_text(uint8_t *d, size_t offset, size_t width, uint8_t pad, const char *s) {
    size_t n = strlen(s);
    for (size_t i = 0; i < width; i++) d[offset + i] = i < n ? (uint8_t)s[i] : pad;
}

static void put16(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint64_t v) {
    put16(p, v >> 16);
    put16(p + 2, v);
}

/* _get_szl_data: false for an SZL ID the server does not know. */
static bool szl_data(uint8_t cpu, unsigned id, s7_buf *b) {
    if (id == 0x001C) {
        uint8_t d[210] = {0};
        place_text(d, 6, 24, 0, "SNAP7-SERVER");
        place_text(d, 40, 24, 0, "CPU 315-2 PN/DP");
        place_text(d, 108, 26, 0, "Original Siemens Equipment");
        place_text(d, 142, 24, 0, "S C-C2UR28922012");
        place_text(d, 176, 32, 0, "CPU 315-2 PN/DP");
        s7_buf_append(b, d, sizeof d);
    } else if (id == 0x0011) {
        uint8_t mlfb[20];
        place_text(mlfb, 0, 20, 0x20, "6ES7 315-2EH14-0AB0");
        static const uint8_t tail[6] = {0, 0, 0, 1, 0, 0};
        s7_buf_u16(b, 28);
        s7_buf_u16(b, 3);
        s7_buf_u16(b, 1);
        s7_buf_append(b, mlfb, 20);
        s7_buf_append(b, tail, 6);
        s7_buf_u16(b, 6);
        s7_buf_append(b, mlfb, 20);
        s7_buf_append(b, tail, 6);
        s7_buf_u16(b, 7);
        uint8_t blanks[20];
        memset(blanks, 0x20, 20);
        s7_buf_append(b, blanks, 20);
        static const uint8_t version[6] = {0, 0, 0x56, 3, 3, 0};
        s7_buf_append(b, version, 6);
    } else if (id == 0x0131) {
        uint8_t record[40] = {0};
        put16(record, 1);
        put16(record + 2, 480);
        put16(record + 4, 32);
        put32(record + 6, 12);
        put32(record + 10, 12);
        s7_buf_u16(b, 40);
        s7_buf_u16(b, 1);
        s7_buf_append(b, record, 40);
    } else if (id == 0x0232) {
        uint8_t d[16] = {0, 12, 0, 1, 0, 4, 0, 1};
        s7_buf_append(b, d, 16);
    } else if (id == 0x0424) {
        unsigned event = cpu == 8 ? 0x4302 : cpu == 4 ? 0x4304 : 0;
        uint8_t d[24] = {0, 20, 0, 1, (uint8_t)(event >> 8), (uint8_t)event, 0xFF, cpu};
        s7_buf_append(b, d, 24);
    } else if (id == 0x0000) {
        /* LENTHDR 2, N_DR 7, the IDs */
        static const uint8_t d[18] = {0x00, 0x02, 0x00, 0x07, 0x00, 0x00, 0x00, 0x11, 0x00,
                                      0x1C, 0x00, 0xA0, 0x01, 0x31, 0x02, 0x32, 0x04, 0x24};
        s7_buf_append(b, d, sizeof d);
    } else if (id == 0x00A0) {
        /* the diagnostic buffer: one record, event 0x4302 at 2024-01-01 00:00:00.000 (a Monday) */
        static const uint8_t d[24] = {0, 20, 0, 1, 0x43, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x24, 0x01, 0x01, 0, 0, 0, 0, 0x02};
        s7_buf_append(b, d, sizeof d);
    } else {
        return false;
    }
    return true;
}

static int compare_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void user_data_error(s7_buf *b, uint16_t sequence, uint8_t group, uint8_t sub, uint8_t seq, uint16_t code) {
    static const uint8_t head[] = {0x32, 0x07, 0x00, 0x00};
    s7_buf_append(b, head, 4);
    s7_buf_u16(b, sequence);
    s7_buf_u16(b, 12);
    s7_buf_u16(b, 4);
    uint8_t params[10] = {0x00, 0x01, 0x12, 0x08, 0x12, (uint8_t)(0x80 | group), sub, seq, 0x00, 0x00};
    s7_buf_append(b, params, 10);
    s7_buf_u16(b, code);
    s7_buf_u32(b, 0x0A000000u);
}

/* The answer to a USER_DATA job: 0 with *null_ack or data in *d, or an error code. */
static uint16_t user_data_answer(s7_server_core *core, const s7_server_clock *now, uint8_t group, uint8_t sub,
                                 const uint8_t *data, size_t dl, bool *null_ack, s7_buf *d) {
    *null_ack = false;
    const uint8_t *raw = NULL;
    size_t rn = 0;
    bool has = dl > 0;
    if (has) section_data(data, dl, &raw, &rn);
    if (group == 3) {
        if (sub == 1) {
            size_t n = 0;
            for (size_t i = 0; i < core->area_count; i++) n += core->areas[i].code == 0x84;
            if (n > 65535) return 0x8000;
            static const uint8_t types[7] = {0x38, 0x45, 0x43, 0x41, 0x42, 0x44, 0x46};
            for (int i = 0; i < 7; i++) {
                s7_buf_u8(d, 0x30);
                s7_buf_u8(d, types[i]);
                s7_buf_u16(d, (uint16_t)(types[i] == 0x41 ? n : 0));
            }
            return 0;
        }
        if (sub == 2) {
            if (!has) return 0x8000;
            uint8_t target = rn >= 2 && raw[0] == 0x30 ? raw[1] : rn >= 1 ? raw[0] : 0x41;
            if (target != 0x41) return 0;
            size_t n = 0;
            uint32_t *dbs = malloc((core->area_count + 1) * sizeof *dbs);
            if (!dbs) return 0x8000;
            for (size_t i = 0; i < core->area_count; i++)
                if (core->areas[i].code == 0x84) dbs[n++] = core->areas[i].index;
            qsort(dbs, n, sizeof *dbs, compare_u32);
            uint16_t result = 0;
            for (size_t i = 0; i < n; i++)
                if (dbs[i] > 65535) result = 0x8000;
            for (size_t i = 0; i < n && !result; i++) {
                s7_buf_u16(d, (uint16_t)dbs[i]);
                s7_buf_u16(d, 0);
            }
            free(dbs);
            return result;
        }
        if (sub == 3) {
            if (!has) return 0x8000;
            uint8_t type;
            uint64_t num;
            if (rn >= 2 && raw[0] == 0x30) {
                if (rn >= 8) {
                    type = raw[1];
                    num = 0;
                    bool digits = true;
                    for (size_t i = 2; i < 7; i++) {
                        if (raw[i] < '0' || raw[i] > '9') digits = false;
                        num = num * 10 + (uint64_t)(raw[i] - '0');
                    }
                    if (!digits) num = 1;
                } else if (rn >= 3) {
                    type = raw[0];
                    num = be16(raw + 1);
                } else {
                    type = 0x41;
                    num = 1;
                }
            } else if (rn >= 3) {
                type = raw[0];
                num = be16(raw + 1);
            } else {
                type = 0x41;
                num = 1;
            }
            if (type != 0x41) return 0x8104;
            s7_server_area *a = num <= UINT32_MAX ? s7_server_core_area(core, 0x84, (uint32_t)num) : NULL;
            if (!a) return 0x8104;
            if (num > 65535 || a->size > 65535) return 0x8000;
            uint8_t info[78] = {0};
            info[0] = 0x30;
            info[1] = 0x41;
            info[11] = 0x41;
            put16(info + 12, num);
            put32(info + 14, a->size);
            put16(info + 40, a->size);
            memcpy(info + 42, "SNAP7EMUEMULATORDB", 18);
            info[66] = 1;
            s7_buf_append(d, info, 78);
            return 0;
        }
        return 0x8104;
    }
    if (group == 4) {
        if (!has) return 0x8000;
        unsigned id = rn >= 4 ? be16(raw) : 0, index = rn >= 4 ? be16(raw + 2) : 0;
        s7_buf_u16(d, (uint16_t)id);
        s7_buf_u16(d, (uint16_t)index);
        return szl_data(core->cpu, id, d) ? 0 : 0x8104;
    }
    if (group == 7) {
        if (sub == 1) {
            uint8_t c[10] = {0x00,
                             now->year < 2000 ? 0x19 : 0x20,
                             to_bcd(now->year % 100),
                             to_bcd(now->month),
                             to_bcd(now->day),
                             to_bcd(now->hour),
                             to_bcd(now->minute),
                             to_bcd(now->second),
                             to_bcd(now->millisecond / 10),
                             (uint8_t)((uint64_t)now->millisecond % 10 * 16 + now->weekday)};
            s7_buf_append(d, c, 10);
            return 0;
        }
        if (sub == 2) {
            if (!has) return 0x8000;
            if (!clock_valid(raw, rn)) return 0x8104;
            *null_ack = true;
            return 0;
        }
        return 0x8104;
    }
    if (group == 5) {
        *null_ack = true;
        return 0;
    }
    return 0x8104;
}

static void handle_user_data(s7_server_core *core, const s7_server_clock *now, const request *r, s7_buf *out) {
    if (r->pl < 8) {
        user_data_error(out, r->sequence, 0, 0, 0, 0x8104);
        return;
    }
    uint8_t group = r->params[5] & 0x0F, sub = r->params[6], seq = r->params[7];
    bool null_ack;
    s7_buf d;
    s7_buf_init(&d);
    uint16_t code = user_data_answer(core, now, group, sub, r->data, r->dl, &null_ack, &d);
    if (code == 0 && !null_ack && d.size + 4 > 65535) code = 0x8000;
    if (code) {
        user_data_error(out, r->sequence, group, sub, seq, code);
    } else {
        static const uint8_t head[] = {0x32, 0x07, 0x00, 0x00};
        s7_buf_append(out, head, 4);
        s7_buf_u16(out, r->sequence);
        s7_buf_u16(out, 12);
        s7_buf_u16(out, (uint16_t)(null_ack ? 4 : d.size + 4));
        uint8_t params[12] = {0x00, 0x01, 0x12, 0x08, 0x12, (uint8_t)(0x80 | group), sub, seq, 0, 0, 0, 0};
        s7_buf_append(out, params, 12);
        if (null_ack) {
            s7_buf_u32(out, 0x0A000000u);
        } else {
            s7_buf_u8(out, 0xFF);
            s7_buf_u8(out, 0x09);
            s7_buf_u16(out, (uint16_t)d.size);
            s7_buf_append(out, d.data, d.size);
        }
    }
    s7_buf_free(&d);
}

/* ---- PLC control, upload, download ---- */

static bool occurs(const char *needle, const uint8_t *hay, size_t n) {
    size_t k = strlen(needle);
    for (size_t i = 0; i + k <= n; i++)
        if (memcmp(hay + i, needle, k) == 0) return true;
    return false;
}

static bool control_starts(const uint8_t *p, size_t n) {
    return occurs("P_PROGRAM", p, n) || !(occurs("_MODU", p, n) || occurs("_GARB", p, n) || occurs("_DELE", p, n));
}

/* f"{n:05d}" */
static void digits5(s7_buf *b, uint64_t n) {
    char text[24];
    int len = 0;
    do {
        text[len++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    for (int i = len; i < 5; i++) s7_buf_u8(b, '0');
    while (len) s7_buf_u8(b, (uint8_t)text[--len]);
}

static bool ascii_int(const uint8_t *p, size_t n, uint64_t *v) {
    if (n == 0) return false;
    uint64_t x = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') return false;
        x = x * 10 + (uint64_t)(p[i] - '0');
    }
    *v = x;
    return true;
}

static void start_upload(s7_server_core *core, s7_server_session *s, const request *r, s7_buf *out) {
    const uint8_t *p = r->params;
    if (!(r->pl == 18 && p[0] == 0x1D && p[8] == 9 && p[9] == 0x5F && p[10] == 0x30 && p[17] == 0x41)) {
        error_reply(out, r->sequence, 0x8104);
        return;
    }
    uint64_t num;
    if (!ascii_int(p + 12, 5, &num)) {
        error_reply(out, r->sequence, 0x8104);
        return;
    }
    s7_server_area *a = p[11] == 0x41 ? s7_server_core_area(core, 0x84, (uint32_t)num) : NULL;
    if (!a) {
        error_reply(out, r->sequence, 0xD209);
        return;
    }
    s7_buf params;
    s7_buf_init(&params);
    static const uint8_t head[11] = {0x1D, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0};
    s7_buf_append(&params, head, 11);
    digits5(&params, 36 + (uint64_t)a->size + S7_BLOCK_FOOTER_SIZE);
    ack_data(out, r->sequence, params.data, params.size, NULL, 0);
    s7_buf_free(&params);
    s->uploading = true;
    s->upload_block = (uint32_t)num;
    s->upload_offset = 0;
}

static void upload(s7_server_core *core, s7_server_session *s, const request *r, s7_buf *out) {
    const uint8_t *p = r->params;
    if (!s->uploading || !(r->pl == 8 && p[0] == 0x1E && p[7] == 1)) {
        error_reply(out, r->sequence, 0x8104);
        return;
    }
    s7_server_area *a = s7_server_core_area(core, 0x84, s->upload_block);
    const uint8_t *code = a ? a->data : NULL;
    size_t code_size = a ? a->size : 0;
    size_t size = code_size + S7_BLOCK_FOOTER_SIZE; /* the DB bytes as MC7 code, then a zero footer */
    uint8_t header[36] = {0};
    size_t hn = 0;
    if (s->upload_offset == 0) {
        if (s->upload_block > 65535 || code_size > 65535) {
            error_reply(out, r->sequence, 0x8000);
            return;
        }
        static const uint8_t start[6] = {0, 0, 1, 0, 5, 0x0A};
        memcpy(header, start, 6);
        put16(header + 6, s->upload_block);
        put32(header + 8, 36 + (uint64_t)size);
        put16(header + 34, code_size);
        hn = 36;
    }
    size_t offset = s->upload_offset < size ? s->upload_offset : size;
    size_t chunk = size - offset;
    if (chunk > 462 - hn) chunk = 462 - hn;
    size_t next = s->upload_offset + chunk;
    s7_buf data;
    s7_buf_init(&data);
    s7_buf_u16(&data, (uint16_t)(hn + chunk));
    s7_buf_u8(&data, 0);
    s7_buf_u8(&data, 0xFB);
    s7_buf_append(&data, header, hn);
    for (size_t i = offset; i < offset + chunk; i++) s7_buf_u8(&data, i < code_size ? code[i] : 0);
    uint8_t params[2] = {0x1E, next >= size ? 0 : 1};
    ack_data(out, r->sequence, params, 2, data.data, data.size);
    s7_buf_free(&data);
    s->upload_offset = next;
}

static void end_upload(s7_server_core *core, s7_server_session *s, const request *r, s7_buf *out) {
    const uint8_t *p = r->params;
    if (!s->uploading || !(r->pl == 8 && p[0] == 0x1F && p[7] == 1)) {
        error_reply(out, r->sequence, 0x8104);
        return;
    }
    s7_server_area *a = s7_server_core_area(core, 0x84, s->upload_block);
    if (!a) {
        error_reply(out, r->sequence, 0x8000);
        return;
    }
    if (s->upload_offset < a->size + S7_BLOCK_FOOTER_SIZE) {
        error_reply(out, r->sequence, 0x8104);
        return;
    }
    static const uint8_t params[1] = {0x1F};
    ack_data(out, r->sequence, params, 1, NULL, 0);
    s->uploading = false;
}

static size_t a_size_or_zero(const s7_server_area *a) { return a ? a->size : 0; }

/* Downloaded bytes that are a DB block: a compact header (format 1, language DB) declaring `mc7` bytes of MC7
   code, which the bytes hold after the header (python-snap7's _is_block). */
static bool is_block(const uint8_t *data, size_t size, int64_t mc7) {
    return mc7 >= 0 && (int64_t)size >= 36 + mc7 && data[2] == 1 && data[4] == 5 && (int64_t)be16(data + 34) == mc7;
}

static void request_download(s7_server_core *core, s7_server_session *s, const request *r, s7_buf *out) {
    const uint8_t *p = r->params;
    static const uint8_t head[8] = {0x1A, 0, 1, 0, 0, 0, 0, 0};
    static const uint8_t mid[3] = {0x09, 0x5F, 0x30};
    static const uint8_t tag[3] = {0x50, 0x0D, 0x31};
    uint64_t num, declared, mc7;
    if (!(r->pl == 32 && memcmp(p, head, 8) == 0 && memcmp(p + 8, mid, 3) == 0 && memcmp(p + 17, tag, 3) == 0 &&
          r->dl == 0) ||
        !ascii_int(p + 12, 5, &num) || !ascii_int(p + 20, 6, &declared) || !ascii_int(p + 26, 6, &mc7) ||
        p[11] != 0x41) {
        error_reply(out, r->sequence, 0x8104);
        return;
    }
    s7_server_area *a = s7_server_core_area(core, 0x84, (uint32_t)num);
    /* Bytes that fit the DB are stored as they are; a larger download must be a block whose MC7 code fits. */
    bool fits = declared <= a_size_or_zero(a);
    bool may_be_block = mc7 <= a_size_or_zero(a) && declared >= mc7 + 36;
    if (!a || mc7 > declared || !(fits || may_be_block)) {
        error_reply(out, r->sequence, 0x8104);
        return;
    }
    static const uint8_t params[1] = {0x1A};
    ack_data(out, r->sequence, params, 1, NULL, 0);
    s->downloading = true;
    s->download_block = (uint32_t)num;
    s7_buf_clear(&s->download_data);
    s->download_max = (int64_t)declared;
    s->download_mc7 = (int64_t)mc7;
    s->download_phase = PHASE_START_ACK;
    s->download_sequence = r->sequence;
}

/* _build_download_service_request: ask for the next fragment (0x1B) or the end (0x1C). */
static void service_request(s7_server_session *s, uint8_t function, s7_buf *out) {
    s->download_sequence = (uint16_t)(s->download_sequence + 1);
    s7_buf params;
    s7_buf_init(&params);
    uint8_t head[12] = {function, 0, 0, 0, 0, 0, 0, 0, 0x09, 0x5F, 0x30, 0x41};
    s7_buf_append(&params, head, 12);
    digits5(&params, s->download_block);
    s7_buf_u8(&params, 0x50);
    static const uint8_t job[4] = {0x32, 0x01, 0x00, 0x00};
    s7_buf_append(out, job, 4);
    s7_buf_u16(out, s->download_sequence);
    s7_buf_u16(out, (uint16_t)params.size);
    s7_buf_u16(out, 0);
    s7_buf_append(out, params.data, params.size);
    s7_buf_free(&params);
}

static void end_download(s7_server_session *s) {
    s->downloading = false;
    s7_buf_clear(&s->download_data);
}

/* _handle_download_response: false for no reply. */
static bool download_response(s7_server_core *core, s7_server_session *s, const uint8_t *pdu, size_t n, s7_buf *out) {
    uint16_t sequence = n >= 6 ? be16(pdu + 4) : 0;
    size_t pl = (size_t)at(pdu, n, 6) << 8 | at(pdu, n, 7);
    size_t dl = (size_t)at(pdu, n, 8) << 8 | at(pdu, n, 9);
    bool ok = s->downloading && n >= 12 && pdu[0] == 0x32 && pdu[1] == 0x03 && be16(pdu + 4) == s->download_sequence &&
              be16(pdu + 10) == 0 && n == 12 + pl + dl;
    if (ok) {
        const uint8_t *params = pdu + 12, *data = pdu + 12 + pl;
        if (s->download_phase == PHASE_FINISH) {
            s7_server_area *a = s7_server_core_area(core, 0x84, s->download_block);
            const uint8_t *stored = s->download_data.data;
            size_t stored_size = s->download_data.size;
            if (is_block(stored, stored_size, s->download_mc7)) {
                stored += 36;
                stored_size = (size_t)s->download_mc7;
            }
            if (pl == 1 && params[0] == 0x1C && dl == 0 && a && (int64_t)s->download_data.size == s->download_max &&
                stored_size <= a->size) {
                if (stored_size) memcpy(a->data, stored, stored_size);
                end_download(s);
                return false;
            }
        } else if (s->download_phase == PHASE_FRAGMENT && pl == 2 && params[0] == 0x1B && dl >= 4) {
            uint8_t more = params[1];
            const uint8_t *payload = data + 4;
            size_t pn = dl - 4;
            int64_t size = (int64_t)(s->download_data.size + pn);
            if (!(more > 1 || be16(data + 2) != 0xFB || be16(data) != pn || pn > 462 || size > s->download_max ||
                  (more == 0) != (size == s->download_max) || (pn == 0 && more == 1))) {
                s7_buf_append(&s->download_data, payload, pn);
                s->download_phase = more == 0 ? PHASE_FINISH : PHASE_FRAGMENT;
                service_request(s, more == 0 ? 0x1C : 0x1B, out);
                return true;
            }
        }
    }
    error_reply(out, sequence, 0x8104);
    end_download(s);
    return true;
}

/* Server._process_request: false when the server sends nothing. */
static bool handle(s7_server_core *core, s7_server_session *s, const s7_server_clock *now, const uint8_t *pdu, size_t n,
                   s7_buf *out) {
    if (n >= 2 && pdu[1] == 0x03) return download_response(core, s, pdu, n, out);
    request r;
    if (!parse_request(pdu, n, &r)) return false;
    if (s->downloading) {
        error_reply(out, r.sequence, 0x8104);
        return true;
    }
    if (r.pdu_type == 0x07) {
        handle_user_data(core, now, &r, out);
        return true;
    }
    if (r.pl == 0) return false;
    switch (r.params[0]) {
    case 0xF0: handle_setup(s, &r, out); break;
    case 0x04: handle_read(core, &r, out); break;
    case 0x05: handle_write(core, &r, out); break;
    case 0x28: {
        static const uint8_t params[1] = {0x28};
        ack_data(out, r.sequence, params, 1, NULL, 0);
        if (control_starts(r.params, r.pl)) core->cpu = S7_SERVER_CPU_RUN;
        break;
    }
    case 0x29: {
        static const uint8_t params[1] = {0x29};
        ack_data(out, r.sequence, params, 1, NULL, 0);
        core->cpu = S7_SERVER_CPU_STOP;
        break;
    }
    case 0x1D: start_upload(core, s, &r, out); break;
    case 0x1E: upload(core, s, &r, out); break;
    case 0x1F: end_upload(core, s, &r, out); break;
    case 0x1A: request_download(core, s, &r, out); break;
    case 0x1B:
    case 0x1C: error_reply(out, r.sequence, 0x8104); break;
    default: error_reply(out, r.sequence, 0x8001); break;
    }
    return true;
}

s7_status s7_server_serve(s7_server_core *core, s7_server_session *s, const s7_server_clock *clock, const uint8_t *pdu,
                          size_t size, s7_bytes frames[2], size_t *count) {
    if (!core || !s || !clock || !frames || !count || (size && !pdu)) return S7_ERR_ARGUMENT;
    *count = 0;
    frames[0] = frames[1] = (s7_bytes){NULL, 0};
    s7_buf b;
    s7_buf_init(&b);
    if (handle(core, s, clock, pdu, size, &b)) {
        s7_status st = s7_buf_take(&b, &frames[0]);
        if (st != S7_OK) return st;
        (*count)++;
    }
    if (s->downloading && s->download_phase == PHASE_START_ACK) {
        s->download_phase = PHASE_FRAGMENT;
        service_request(s, 0x1B, &b);
        s7_status st = s7_buf_take(&b, &frames[*count]);
        if (st != S7_OK) return st;
        (*count)++;
    }
    s7_buf_free(&b);
    return S7_OK;
}

/* ---- the ISO connection ---- */

static void tpkt(s7_buf *out, const uint8_t *payload, size_t n) {
    s7_buf_u8(out, 3);
    s7_buf_u8(out, 0);
    s7_buf_u16(out, (uint16_t)(n + 4));
    s7_buf_append(out, payload, n);
}

/* _parse_cotp_cr: false for no connection request. */
static bool parse_cr(s7_server_session *s, const uint8_t *p, size_t n) {
    if (n < 7 || p[1] != 0xE0) return false;
    s->dst_ref = be16(p + 4);
    s->tpdu_size = 0x0A;
    s->has_calling = s->has_called = false;
    const uint8_t *q = p + 7;
    size_t left = n - 7;
    while (left >= 2) {
        uint8_t code = q[0];
        size_t len = q[1];
        if (left - 2 < len) break;
        const uint8_t *v = q + 2;
        if (code == 0xC0) {
            if (len == 1 && v[0] >= 7 && v[0] <= 13) s->tpdu_size = v[0];
        } else if (code == 0xC1) {
            s->has_calling = true;
            s->calling_size = (uint8_t)len;
            memcpy(s->calling, v, len);
        } else if (code == 0xC2) {
            s->has_called = true;
            s->called_size = (uint8_t)len;
            memcpy(s->called, v, len);
        }
        q += 2 + len;
        left -= 2 + len;
    }
    return true;
}

/* _build_cotp_cc: false where struct.pack would raise. */
static bool connection_confirm(const s7_server_session *s, s7_buf *out) {
    size_t params = 3 + (s->has_calling ? 2u + s->calling_size : 0u) + (s->has_called ? 2u + s->called_size : 0u);
    if (6 + params > 255) return false;
    uint8_t cc[6 + 255 + 1];
    size_t n = 0;
    cc[n++] = (uint8_t)(6 + params);
    cc[n++] = 0xD0;
    cc[n++] = (uint8_t)(s->dst_ref >> 8);
    cc[n++] = (uint8_t)s->dst_ref;
    cc[n++] = 0;
    cc[n++] = 1;
    cc[n++] = 0;
    cc[n++] = 0xC0;
    cc[n++] = 1;
    cc[n++] = s->tpdu_size;
    if (s->has_calling) {
        cc[n++] = 0xC1;
        cc[n++] = s->calling_size;
        memcpy(cc + n, s->calling, s->calling_size);
        n += s->calling_size;
    }
    if (s->has_called) {
        cc[n++] = 0xC2;
        cc[n++] = s->called_size;
        memcpy(cc + n, s->called, s->called_size);
        n += s->called_size;
    }
    tpkt(out, cc, n);
    return true;
}

#define MAX_REASSEMBLED (1024u * 1024u)

/* Send one PDU in a data frame: false where the TPKT length does not fit 16 bits. */
static bool send_pdu(const s7_bytes *pdu, s7_buf *out) {
    if (pdu->size + 7 > 65535) return false;
    s7_buf_u8(out, 3);
    s7_buf_u8(out, 0);
    s7_buf_u16(out, (uint16_t)(pdu->size + 7));
    s7_buf_u8(out, 2);
    s7_buf_u8(out, 0xF0);
    s7_buf_u8(out, 0x80);
    s7_buf_append(out, pdu->data, pdu->size);
    return true;
}

/* Process the buffered input: true while more input could continue the session. */
static s7_status process(s7_server_core *core, s7_server_session *s, const s7_server_clock *clock, s7_buf *out) {
    while (!s->closed) {
        const uint8_t *in = s->input.data;
        size_t n = s->input.size;
        if (n < 4) return S7_OK;
        size_t length = be16(in + 2);
        if (!s->accepted) {
            if (in[0] != 3 || length < 4) {
                s->closed = true;
                break;
            }
            if (n < length) return S7_OK;
            if (!parse_cr(s, in + 4, length - 4) || !connection_confirm(s, out)) {
                s->closed = true;
                break;
            }
            s->accepted = true;
            s7_buf_consume(&s->input, length);
            continue;
        }
        if (in[0] != 3 || length <= 4) {
            s->closed = true;
            break;
        }
        if (n < length) return S7_OK;
        if (length - 4 < 3) {
            s->closed = true;
            break;
        }
        uint8_t type = in[5], eot = in[6];
        const uint8_t *fragment = in + 7;
        size_t fn = length - 7;
        if (type == 0x80) {
            uint8_t dc[6] = {5, 0xC0, (uint8_t)(s->dst_ref >> 8), (uint8_t)s->dst_ref, 0, 1};
            tpkt(out, dc, 6);
            s->closed = true;
            break;
        }
        if (type != 0xF0 || s->pdu.size + fn > MAX_REASSEMBLED) {
            s->closed = true;
            break;
        }
        s7_buf_append(&s->pdu, fragment, fn);
        s7_buf_consume(&s->input, length);
        if (!(eot & 0x80)) continue;
        s7_bytes frames[2];
        size_t count;
        s7_status st = s7_server_serve(core, s, clock, s->pdu.data, s->pdu.size, frames, &count);
        s7_buf_clear(&s->pdu);
        if (st != S7_OK) return st;
        for (size_t i = 0; i < count; i++) {
            if (!s->closed && !send_pdu(&frames[i], out)) s->closed = true;
            s7_bytes_free(&frames[i]);
        }
    }
    /* The connection ends: so do its upload and download. */
    s->uploading = false;
    end_download(s);
    return S7_OK;
}

s7_status s7_server_session_feed(s7_server_core *core, s7_server_session *s, const s7_server_clock *clock,
                                 const uint8_t *data, size_t size, s7_bytes *out, bool *closed) {
    if (!core || !s || !clock || !out || !closed || (size && !data)) return S7_ERR_ARGUMENT;
    s7_buf o;
    s7_buf_init(&o);
    if (!s->closed) s7_buf_append(&s->input, data, size);
    if (s->input.failed) return S7_ERR_NO_MEMORY;
    s7_status st = process(core, s, clock, &o);
    *closed = s->closed;
    if (s->closed) {
        s7_buf_clear(&s->input);
        s7_buf_clear(&s->pdu);
    }
    if (st != S7_OK) {
        s7_buf_free(&o);
        return st;
    }
    return s7_buf_take(&o, out);
}
