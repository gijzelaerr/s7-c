/* The oracle kinds past the S7 PDU codecs: values, tags, and (in later files) the rest. */
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "oracle_text.h"
#include "s7/db.h"
#include "s7/iso.h"
#include "s7/logo.h"
#include "s7/partner.h"
#include "s7/optimizer.h"
#include "s7/szl.h"
#include "s7/tags.h"
#include "s7/values.h"

static char *dup_text(const char *s) {
    text t;
    text_init(&t);
    text_add(&t, s);
    return text_take(&t);
}

static char *reject(void) { return dup_text("reject"); }

/* A decimal natural number that fits 64 bits (larger ones fit no value either). */
static int nat_exact(const char *s, uint64_t *value) {
    if (*s == '\0') return 0;
    uint64_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '_') {
            if (p == s || p[1] == '\0' || p[1] == '_') return 0;
            continue;
        }
        if (*p < '0' || *p > '9') return 0;
        unsigned digit = (unsigned)(*p - '0');
        if (v > (UINT64_MAX - digit) / 10) return 0;
        v = v * 10 + digit;
    }
    *value = v;
    return 1;
}

static int int_exact(const char *s, int64_t *value) {
    int negative = *s == '-';
    if (*s == '-' || *s == '+') s++;
    uint64_t magnitude;
    if (!nat_exact(s, &magnitude)) return 0;
    if (negative ? magnitude > (uint64_t)INT64_MAX + 1 : magnitude > (uint64_t)INT64_MAX) return 0;
    *value = negative ? (int64_t)(0 - magnitude) : (int64_t)magnitude;
    return 1;
}

static const char *area_text(s7_area area) {
    switch (area) {
    case S7_AREA_DB: return "DB";
    case S7_AREA_MK: return "MK";
    case S7_AREA_PE: return "PE";
    default: return "PA";
    }
}

static char *run_tag(char **w, size_t n, int render) {
    bytes address;
    if (n != 3 || !parse_hex(w[2], &address)) return reject();
    s7_tag tag;
    s7_tag_dialect dialect;
    s7_status status = s7_parse_tag((const char *)address.data, address.size, strcmp(w[1], "1") == 0, &tag, &dialect);
    bytes_free(&address);
    if (status != S7_OK) return reject();
    char rendered[256];
    text t;
    text_init(&t);
    if (render) {
        if (s7_render_nodes7(&tag, rendered, sizeof rendered) != S7_OK) return reject();
        text_add(&t, "accept ");
        text_hex(&t, (const uint8_t *)rendered, strlen(rendered));
        return text_take(&t);
    }
    size_t rendered_length;
    if (s7_render_plc4x(&tag, rendered, sizeof rendered, &rendered_length) != S7_OK) return reject();
    text_addf(&t, "accept %s %s %" PRIu32 " %" PRIu32 " %" PRIu32 " ", dialect == S7_TAG_PLC4X ? "plc4x" : "nodes7",
              area_text(tag.area), tag.db, tag.offset, tag.bit);
    text_hex(&t, (const uint8_t *)tag.datatype, tag.datatype_length);
    text_addf(&t, " %" PRIu32 " ", tag.count);
    text_hex(&t, (const uint8_t *)rendered, rendered_length);
    return text_take(&t);
}

static char *run_value(char **w, size_t n) {
    bytes data;
    if (n != 3 || !parse_hex(w[2], &data)) return reject();
    const char *kind = w[1];
    text t;
    text_init(&t);
    s7_status status = S7_ERR_ARGUMENT;
    uint32_t u32;
    uint64_t u64;
    if (strcmp(kind, "date") == 0) {
        if ((status = s7_decode_date(data.data, data.size, &u32)) == S7_OK) text_addf(&t, "accept %" PRIu32, u32);
    } else if (strcmp(kind, "tod") == 0) {
        if ((status = s7_decode_tod(data.data, data.size, &u32)) == S7_OK) text_addf(&t, "accept %" PRIu32, u32);
    } else if (strcmp(kind, "ltod") == 0) {
        if ((status = s7_decode_ltod(data.data, data.size, &u64)) == S7_OK) text_addf(&t, "accept %" PRIu64, u64);
    } else if (strcmp(kind, "ldt") == 0) {
        if ((status = s7_decode_ldt(data.data, data.size, &u64)) == S7_OK) text_addf(&t, "accept %" PRIu64, u64);
    } else if (strcmp(kind, "char") == 0) {
        if ((status = s7_decode_char(data.data, data.size, &u32)) == S7_OK) text_addf(&t, "accept %" PRIu32, u32);
    } else if (strcmp(kind, "wchar") == 0) {
        if ((status = s7_decode_wchar(data.data, data.size, &u32)) == S7_OK) text_addf(&t, "accept %" PRIu32, u32);
    } else if (strcmp(kind, "s5time") == 0) {
        if ((status = s7_decode_s5time(data.data, data.size, &u32)) == S7_OK) text_addf(&t, "accept %" PRIu32, u32);
    } else if (strcmp(kind, "time") == 0) {
        int32_t i32;
        if ((status = s7_decode_time(data.data, data.size, &i32)) == S7_OK) text_addf(&t, "accept %" PRId32, i32);
    } else if (strcmp(kind, "ltime") == 0) {
        int64_t i64;
        if ((status = s7_decode_ltime(data.data, data.size, &i64)) == S7_OK) text_addf(&t, "accept %" PRId64, i64);
    } else if (strcmp(kind, "dt") == 0) {
        s7_dt v;
        if ((status = s7_decode_dt(data.data, data.size, &v)) == S7_OK)
            text_addf(&t, "accept %d %d %d %d %d %d %d %d", v.year, v.month, v.day, v.hour, v.minute, v.second,
                      v.millisecond, v.weekday);
    } else if (strcmp(kind, "dtl") == 0) {
        s7_dtl v;
        if ((status = s7_decode_dtl(data.data, data.size, &v)) == S7_OK)
            text_addf(&t, "accept %d %d %d %d %d %d %d %" PRIu32, v.year, v.month, v.day, v.weekday, v.hour, v.minute,
                      v.second, v.nanosecond);
    }
    bytes_free(&data);
    if (status != S7_OK) {
        free(t.data);
        return reject();
    }
    return text_take(&t);
}

/* The datatype and shape of a tagvalue / tagencode request, as DecodeMain's tagOf. */
static int tag_of(const char *datatype, const char *count, const char *bit, s7_tag *tag) {
    uint64_t c, b;
    if (!parse_nat(count, &c) || !parse_nat(bit, &b) || strlen(datatype) > S7_TAG_DATATYPE_MAX) return 0;
    if (c > UINT32_MAX || b > UINT32_MAX) return 0;
    memset(tag, 0, sizeof *tag);
    tag->area = S7_AREA_DB;
    tag->db = 1;
    tag->count = (uint32_t)c;
    tag->bit = (uint32_t)b;
    strcpy(tag->datatype, datatype);
    tag->datatype_length = strlen(datatype);
    return 1;
}

static void value_text(text *t, const s7_tag *tag, const s7_value *v) {
    switch (v->kind) {
    case S7_VALUE_BOOL: text_add(t, v->b ? "1" : "0"); break;
    case S7_VALUE_UNSIGNED:
    case S7_VALUE_FLOAT: text_addf(t, "%" PRIu64, v->u); break;
    case S7_VALUE_SIGNED: text_addf(t, "%" PRId64, v->i); break;
    case S7_VALUE_DT:
        text_addf(t, "%d:%d:%d:%d:%d:%d:%d:%d", v->dt.year, v->dt.month, v->dt.day, v->dt.hour, v->dt.minute,
                  v->dt.second, v->dt.millisecond, v->dt.weekday);
        break;
    case S7_VALUE_DTL:
        text_addf(t, "%d:%d:%d:%d:%d:%d:%d:%" PRIu32, v->dtl.year, v->dtl.month, v->dtl.day, v->dtl.weekday,
                  v->dtl.hour, v->dtl.minute, v->dtl.second, v->dtl.nanosecond);
        break;
    case S7_VALUE_CHARS: text_hex_or_dash(t, v->chars, v->length); break;
    case S7_VALUE_WCHARS:
        if (v->length == 0) text_add(t, "-");
        for (size_t i = 0; i < v->length; i++) text_addf(t, "%04x", v->units[i]);
        break;
    }
    (void)tag;
}

static char *run_tagvalue(char **w, size_t n) {
    s7_tag tag;
    bytes data;
    if (n != 5 || !tag_of(w[1], w[2], w[3], &tag)) return reject();
    if (!parse_hex(w[4], &data)) return reject();
    s7_value *values;
    size_t count;
    s7_status status = s7_decode_tag(&tag, data.data, data.size, &values, &count);
    bytes_free(&data);
    if (status != S7_OK) return reject();
    text t;
    text_init(&t);
    text_add(&t, "accept");
    for (size_t i = 0; i < count; i++) {
        text_add(&t, " ");
        value_text(&t, &tag, &values[i]);
    }
    s7_values_free(values, count);
    return text_take(&t);
}

static int starts_with(const char *s, const char *prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

/* DecodeMain's parseScalar: one value in tagvalue's form, by the datatype's name. */
static int parse_scalar(const char *datatype, char *s, s7_value *v) {
    memset(v, 0, sizeof *v);
    if (strcmp(datatype, "BOOL") == 0) {
        v->kind = S7_VALUE_BOOL;
        if (strcmp(s, "0") == 0) v->b = false;
        else if (strcmp(s, "1") == 0) v->b = true;
        else return 0;
        return 1;
    }
    if (starts_with(datatype, "STRING[") || starts_with(datatype, "FSTRING[")) {
        bytes b;
        if (!parse_hex(s, &b)) return 0;
        v->kind = S7_VALUE_CHARS;
        v->chars = b.data;
        v->length = b.size;
        return 1;
    }
    if (starts_with(datatype, "WSTRING[")) {
        bytes b;
        if (!parse_hex(s, &b)) return 0;
        if (b.size % 2 != 0) {
            bytes_free(&b);
            return 0;
        }
        v->kind = S7_VALUE_WCHARS;
        v->units = malloc(sizeof *v->units * (b.size / 2 + 1));
        if (v->units == NULL) abort();
        for (size_t i = 0; i < b.size / 2; i++) v->units[i] = (uint16_t)(b.data[2 * i] << 8 | b.data[2 * i + 1]);
        v->length = b.size / 2;
        bytes_free(&b);
        return 1;
    }
    static const char *const signed_types[] = {"SINT", "INT", "DINT", "LINT", "TIME", "LTIME"};
    for (size_t i = 0; i < 6; i++) {
        if (strcmp(datatype, signed_types[i]) == 0) {
            v->kind = S7_VALUE_SIGNED;
            return int_exact(s, &v->i);
        }
    }
    if (strcmp(datatype, "DT") == 0 || strcmp(datatype, "DTL") == 0) {
        char *parts[9];
        uint64_t f[8];
        if (split_on(s, ':', parts, 8) != 8) return 0;
        for (size_t i = 0; i < 8; i++)
            if (!nat_exact(parts[i], &f[i]) || f[i] > 0x7fffffff) return 0;
        if (strcmp(datatype, "DT") == 0) {
            v->kind = S7_VALUE_DT;
            s7_dt dt = {(int)f[0], (int)f[1], (int)f[2], (int)f[3], (int)f[4], (int)f[5], (int)f[6], (int)f[7]};
            v->dt = dt;
        } else {
            if (f[7] > UINT32_MAX) return 0;
            v->kind = S7_VALUE_DTL;
            s7_dtl dtl = {(int)f[0], (int)f[1], (int)f[2], (int)f[3], (int)f[4], (int)f[5], (int)f[6], (uint32_t)f[7]};
            v->dtl = dtl;
        }
        return 1;
    }
    v->kind = S7_VALUE_UNSIGNED;
    return nat_exact(s, &v->u);
}

static void free_parsed(s7_value *values, size_t count) {
    for (size_t i = 0; i < count; i++) {
        free(values[i].chars);
        free(values[i].units);
    }
    free(values);
}

static char *run_tagencode(char **w, size_t n) {
    s7_tag tag;
    bytes current;
    if (n != 6 || !tag_of(w[1], w[2], w[3], &tag)) return reject();
    if (!parse_hex(w[4], &current)) return reject();
    size_t count = 1;
    for (const char *p = w[5]; *p; p++) count += *p == ',';
    char **parts = malloc(sizeof *parts * (count + 1));
    s7_value *values = calloc(count + 1, sizeof *values);
    if (parts == NULL || values == NULL) abort();
    split_on(w[5], ',', parts, count);
    int ok = 1;
    for (size_t i = 0; i < count && ok; i++) ok = parse_scalar(w[1], parts[i], &values[i]);
    char *answer = NULL;
    if (ok) {
        s7_bytes out;
        if (s7_encode_tag(&tag, current.data, current.size, values, count, &out) == S7_OK) {
            text t;
            text_init(&t);
            text_add(&t, "accept ");
            text_hex(&t, out.data, out.size);
            s7_bytes_free(&out);
            answer = text_take(&t);
        }
    }
    free_parsed(values, count);
    free(parts);
    bytes_free(&current);
    return answer != NULL ? answer : reject();
}

char *run_routed(char **w, size_t n) {
    /* enc routedcr REF LOCALTSAP SUBNET1 SUBNET2 ADDRESSHEX TARGETTSAP TPDUEXP */
    uint64_t r, local, first, second, tsap, exponent;
    bytes address;
    if (n != 9 || !parse_nat(w[2], &r) || !parse_nat(w[3], &local) || !parse_nat(w[4], &first) ||
        !parse_nat(w[5], &second) || !parse_nat(w[7], &tsap) || !parse_nat(w[8], &exponent))
        return reject();
    if (!parse_hex(w[6], &address)) return reject();
    if (first > 0xffff || second > 0xffff || tsap > 0xffff || address.size < 1 || address.size > 16) {
        bytes_free(&address);
        return reject();
    }
    s7_routing_target target;
    memset(&target, 0, sizeof target);
    target.subnet_first = (uint16_t)first;
    target.subnet_second = (uint16_t)second;
    memcpy(target.address, address.data, address.size);
    target.address_length = address.size;
    target.tsap = (uint16_t)tsap;
    bytes_free(&address);
    s7_bytes out;
    if (s7_encode_cotp_cr((uint16_t)r, (uint16_t)local, NULL, 0, (uint8_t)exponent, &target, &out) != S7_OK)
        return reject();
    text t;
    text_init(&t);
    text_add(&t, "accept ");
    text_hex(&t, out.data, out.size);
    s7_bytes_free(&out);
    return text_take(&t);
}

static char *run_routedtsap(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_routing_target target;
    s7_status status = s7_decode_routed_called_tsap(data.data, data.size, &target);
    bytes_free(&data);
    if (status != S7_OK) return reject();
    text t;
    text_init(&t);
    text_addf(&t, "accept %u %u ", target.subnet_first, target.subnet_second);
    text_hex(&t, target.address, target.address_length);
    text_addf(&t, " %u", target.tsap);
    return text_take(&t);
}

static char *run_diagbuf(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    if (data.size < 4) {
        bytes_free(&data);
        return reject();
    }
    s7_szl szl = {0x00a0, 0, (uint16_t)(data.data[0] << 8 | data.data[1]), (uint16_t)(data.data[2] << 8 | data.data[3]),
                  data.data + 4, data.size - 4};
    s7_diag_entry *entries = calloc((size_t)szl.record_count + 1, sizeof *entries);
    if (entries == NULL) abort();
    size_t count;
    text t;
    text_init(&t);
    s7_status status = s7_parse_diagnostic_buffer(&szl, entries, &count);
    if (status == S7_OK) {
        text_add(&t, "accept");
        for (size_t i = 0; i < count; i++) {
            text_addf(&t, " %u:", entries[i].event_id);
            text_hex(&t, entries[i].info, 10);
            text_add(&t, ":");
            text_hex(&t, entries[i].timestamp, 8);
        }
    }
    free(entries);
    bytes_free(&data);
    if (status != S7_OK) return reject();
    return text_take(&t);
}

static void text_or_dash(text *t, const char *s) { text_hex_or_dash(t, (const uint8_t *)s, strlen(s)); }

static char *run_szlrecord(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_cpu_info c;
    s7_cpu_status state;
    s7_cp_info cp;
    s7_order_code o;
    s7_protection p;
    s7_parse_cpu_info(data.data, data.size, &c);
    s7_status state_status = s7_parse_cpu_state(data.data, data.size, &state);
    s7_parse_cp_info(data.data, data.size, &cp);
    s7_parse_order_code(data.data, data.size, &o);
    s7_parse_protection(data.data, data.size, &p);
    bytes_free(&data);
    text t;
    text_init(&t);
    text_add(&t, "accept ");
    text_or_dash(&t, c.module_type_name);
    text_add(&t, ":");
    text_or_dash(&t, c.serial_number);
    text_add(&t, ":");
    text_or_dash(&t, c.as_name);
    text_add(&t, ":");
    text_or_dash(&t, c.copyright);
    text_add(&t, ":");
    text_or_dash(&t, c.module_name);
    text_add(&t, state_status != S7_OK                ? " raise "
                 : state == S7_CPU_STATUS_RUN          ? " run "
                 : state == S7_CPU_STATUS_STOP         ? " stop "
                                                       : " unknown ");
    text_addf(&t, "%u:%u:%" PRIu32 ":%" PRIu32 " ", cp.max_pdu_length, cp.max_connections, cp.max_mpi_rate,
              cp.max_bus_rate);
    text_or_dash(&t, o.code);
    text_addf(&t, ":%u:%u:%u %u:%u:%u:%u:%u", o.v1, o.v2, o.v3, p.sch_schal, p.sch_par, p.sch_rel, p.bart_sch,
              p.anl_sch);
    return text_take(&t);
}

/* A decimal number from its digits, leading zeros dropped (the value may pass 64 bits). */
static void text_digits(text *t, const char *p, size_t n) {
    while (n > 1 && *p == '0') {
        p++;
        n--;
    }
    char buffer[2] = {0, 0};
    if (n == 0) text_add(t, "0");
    for (size_t i = 0; i < n; i++) {
        buffer[0] = p[i];
        text_add(t, buffer);
    }
}

static char *run_dbspec(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_db_spec spec;
    s7_status status = s7_parse_db_specification((const char *)data.data, data.size, &spec);
    bytes_free(&data);
    if (status != S7_OK) return reject();
    text t;
    text_init(&t);
    text_add(&t, "accept");
    for (size_t i = 0; i < spec.count; i++) {
        const s7_db_spec_entry *e = &spec.entries[i];
        text_add(&t, " ");
        text_hex_or_dash(&t, (const uint8_t *)e->name, e->name_length);
        text_add(&t, ":");
        text_hex_or_dash(&t, (const uint8_t *)e->index, e->index_length);
        text_add(&t, ":");
        text_hex_or_dash(&t, (const uint8_t *)e->type, e->type_length);
        text_add(&t, ":");
        uint64_t byte, bit;
        bool has_bit;
        s7_status offset = s7_db_spec_offset(e, &byte, &bit, &has_bit);
        if (offset == S7_ERR_MALFORMED) {
            text_add(&t, "-");
            continue;
        }
        const char *dot = memchr(e->index, '.', e->index_length);
        size_t int_part = dot != NULL ? (size_t)(dot - e->index) : e->index_length;
        text_digits(&t, e->index, int_part);
        if (has_bit) {
            text_add(&t, ".");
            text_digits(&t, dot + 1, e->index_length - int_part - 1);
        }
    }
    s7_db_spec_free(&spec);
    return text_take(&t);
}

static char *run_optimize(char **w, size_t n) {
    uint64_t g, m, pdu, k;
    if (n != 6 || !parse_nat(w[1], &g) || !parse_nat(w[2], &m) || !parse_nat(w[3], &pdu) || !parse_nat(w[4], &k))
        return reject();
    size_t count = 0;
    if (strcmp(w[5], "-") != 0) {
        count = 1;
        for (const char *p = w[5]; *p; p++) count += *p == ',';
    }
    char **specs = malloc(sizeof *specs * (count + 1));
    s7_read_item *items = calloc(count + 1, sizeof *items);
    if (specs == NULL || items == NULL) abort();
    if (count > 0) split_on(w[5], ',', specs, count);
    int ok = 1;
    for (size_t i = 0; i < count && ok; i++) {
        char *f[6];
        uint64_t v[5];
        ok = split_on(specs[i], '.', f, 5) == 5;
        for (size_t j = 0; j < 5 && ok; j++) ok = parse_nat(f[j], &v[j]) && v[j] <= UINT32_MAX;
        if (ok) {
            items[i].area = (unsigned)v[0];
            items[i].db = (uint32_t)v[1];
            items[i].offset = (uint32_t)v[2];
            items[i].bit = (uint32_t)v[3];
            items[i].length = (uint32_t)v[4];
        }
    }
    char *answer = NULL;
    s7_read_plan plan;
    if (ok && s7_plan_reads(items, count, (uint32_t)(g > UINT32_MAX ? UINT32_MAX : g),
                            (uint32_t)(m > UINT32_MAX ? UINT32_MAX : m), (uint32_t)(pdu > UINT32_MAX ? UINT32_MAX : pdu),
                            (uint32_t)(k > UINT32_MAX ? UINT32_MAX : k), &plan) == S7_OK) {
        text t;
        text_init(&t);
        text_add(&t, "accept");
        for (size_t i = 0; i < plan.packet_count; i++) {
            text_add(&t, " ");
            for (size_t j = 0; j < plan.packets[i].block_count; j++) {
                const s7_read_block *b = &plan.packets[i].blocks[j];
                text_addf(&t, "%s%u.%" PRIu32 ".%" PRIu32 ".%" PRIu32 ".", j ? "/" : "", b->area, b->db, b->start,
                          b->length);
                for (size_t q = 0; q < b->item_count; q++) text_addf(&t, "%s%zu", q ? "+" : "", b->items[q]);
            }
        }
        s7_read_plan_free(&plan);
        answer = text_take(&t);
    }
    free(specs);
    free(items);
    return answer != NULL ? answer : reject();
}

/* An integer as String.toInt? reads it; one too large for 64 bits is clamped (only its sign matters then). */
static int int_clamped(const char *s, int64_t *value) {
    if (int_exact(s, value)) return 1;
    int negative = *s == '-';
    const char *p = (*s == '-' || *s == '+') ? s + 1 : s;
    if (*p == '\0') return 0;
    for (const char *q = p; *q; q++) {
        if (*q == '_') {
            if (q == p || q[1] == '\0' || q[1] == '_') return 0;
            continue;
        }
        if (*q < '0' || *q > '9') return 0;
    }
    *value = negative ? INT64_MIN : INT64_MAX;
    return 1;
}

static const char *logo_kind_text(s7_logo_kind kind) {
    switch (kind) {
    case S7_LOGO_BIT: return "bit";
    case S7_LOGO_BYTE: return "byte";
    case S7_LOGO_WORD: return "word";
    default: return "dword";
    }
}

static int logo_address(const char *hex, s7_logo_address *a) {
    bytes text;
    if (!parse_hex(hex, &text)) return 0;
    int ok = s7_utf8_valid(text.data, text.size) && s7_logo_parse((const char *)text.data, text.size, a) == S7_OK;
    bytes_free(&text);
    return ok;
}

static char *run_logo(char **w, size_t n) {
    s7_logo_address a;
    bytes data;
    if (n != 3 || !parse_hex(w[2], &data)) return reject();
    if (!logo_address(w[1], &a)) {
        bytes_free(&data);
        return reject();
    }
    uint32_t offset;
    size_t size;
    s7_logo_access(&a, &offset, &size);
    char rendered[32];
    size_t length = 0;
    s7_logo_render(&a, rendered, sizeof rendered, &length);
    text t;
    text_init(&t);
    text_addf(&t, "accept %s %" PRIu32 " %" PRIu32 " %zu ", logo_kind_text(a.kind), a.start, offset, size);
    text_hex(&t, (const uint8_t *)rendered, length);
    int32_t value;
    if (s7_logo_decode(&a, data.data, data.size, &value) == S7_OK)
        text_addf(&t, " %" PRId32, value);
    else
        text_add(&t, " -");
    bytes_free(&data);
    return text_take(&t);
}

static char *run_logowrite(char **w, size_t n) {
    s7_logo_address a;
    int64_t value;
    bytes cur;
    if (n != 4 || !int_clamped(w[2], &value) || !parse_hex(w[3], &cur)) return reject();
    uint8_t current = cur.size == 1 ? cur.data[0] : 0;
    size_t cur_size = cur.size;
    bytes_free(&cur);
    if (cur_size != 1 || !logo_address(w[1], &a)) return reject();
    uint8_t out[4];
    size_t size;
    if (s7_logo_encode(&a, value, current, out, &size) != S7_OK) return reject();
    uint32_t offset;
    s7_logo_access(&a, &offset, NULL);
    text t;
    text_init(&t);
    text_addf(&t, "accept %" PRIu32 " ", offset);
    text_hex(&t, out, size);
    return text_take(&t);
}

static char *run_partner(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_bsend_unit u;
    char *answer = NULL;
    if (s7_decode_bsend(data.data, data.size, &u) == S7_OK) {
        text t;
        text_init(&t);
        text_addf(&t, "accept %u %u %u %d %" PRIu32 " ", u.pdu_ref, u.sequence, u.du_ref, u.last ? 1 : 0, u.r_id);
        if (u.has_block_length)
            text_addf(&t, "%u ", u.block_length);
        else
            text_add(&t, "- ");
        text_hex(&t, u.payload, u.payload_size); /* the Lean oracle writes nothing for an empty payload */
        answer = text_take(&t);
    }
    bytes_free(&data);
    return answer ? answer : reject();
}

static char *run_partnerack(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_partner_ack a;
    s7_status st = s7_decode_partner_ack(data.data, data.size, &a);
    bytes_free(&data);
    if (st != S7_OK) return reject();
    text t;
    text_init(&t);
    text_addf(&t, "accept %u %u %u", a.pdu_ref, a.sequence, a.error_code);
    return text_take(&t);
}

static char *run_usend(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_usend_frame f;
    char *answer = NULL;
    if (s7_decode_usend(data.data, data.size, &f) == S7_OK) {
        text t;
        text_init(&t);
        text_addf(&t, "accept %u %" PRIu32, f.pdu_ref, f.r_id);
        for (size_t i = 0; i < f.count; i++) {
            text_add(&t, " ");
            text_hex_or_dash(&t, f.items[i], f.sizes[i]);
        }
        answer = text_take(&t);
    }
    bytes_free(&data);
    return answer ? answer : reject();
}

static char *run_bsendrecv(char **w, size_t n) {
    uint64_t counter;
    if (n != 3) return reject();
    size_t count = 0;
    if (strcmp(w[2], "-") != 0) {
        count = 1;
        for (const char *p = w[2]; *p; p++) count += *p == ',';
    }
    char **parts = malloc(sizeof *parts * (count + 1));
    bytes *frames = calloc(count + 1, sizeof *frames);
    if (!parts || !frames) abort();
    if (count) split_on(w[2], ',', parts, count);
    int ok = 1;
    for (size_t i = 0; i < count && ok; i++) {
        s7_bsend_unit u;
        s7_usend_frame f;
        ok = parse_hex(parts[i], &frames[i]) && (s7_decode_bsend(frames[i].data, frames[i].size, &u) == S7_OK ||
                                                 s7_decode_usend(frames[i].data, frames[i].size, &f) == S7_OK);
    }
    char *answer = NULL;
    if (ok && nat_exact(w[1], &counter)) {
        s7_bsend_receiver r;
        s7_bsend_receiver_init(&r, counter);
        text acks;
        text_init(&acks);
        const char *outcome = "incomplete";
        s7_bytes block = {NULL, 0};
        int failed = 0, done = 0;
        for (size_t i = 0; i < count && !failed && !done; i++) {
            s7_bsend_unit u;
            if (s7_decode_bsend(frames[i].data, frames[i].size, &u) != S7_OK) {
                if (r.fragmented)
                    failed = 1;
                else {
                    outcome = "usend";
                    done = 1;
                }
                continue;
            }
            uint8_t seq;
            s7_bsend_progress progress;
            text_addf(&acks, "%s%u.", acks.size ? "," : "", u.pdu_ref);
            if (s7_bsend_receiver_feed(&r, &u, &seq, &progress) != S7_OK) {
                failed = 1;
                continue;
            }
            text_addf(&acks, "%u", seq);
            if (progress == S7_BSEND_BLOCK) {
                if (s7_bsend_receiver_take(&r, &block) != S7_OK) abort();
                outcome = "block";
                done = 1;
            }
        }
        text t;
        text_init(&t);
        if (failed)
            text_add(&t, "accept error");
        else {
            text_add(&t, "accept ");
            text_add(&t, outcome);
            if (strcmp(outcome, "block") == 0) {
                text_add(&t, ":");
                text_hex_or_dash(&t, block.data, block.size);
            }
            text_add(&t, " ");
            text_add(&t, acks.size ? acks.data : "-");
            text_addf(&t, " %" PRIu64, r.counter);
        }
        s7_bytes_free(&block);
        free(text_take(&acks));
        s7_bsend_receiver_free(&r);
        answer = text_take(&t);
    }
    for (size_t i = 0; i < count; i++) bytes_free(&frames[i]);
    free(frames);
    free(parts);
    return answer ? answer : reject();
}

char *run_kind(char **w, size_t n) {
    const char *kind = w[0];
    if (strcmp(kind, "logo") == 0) return run_logo(w, n);
    if (strcmp(kind, "logowrite") == 0) return run_logowrite(w, n);
    if (strcmp(kind, "partner") == 0) return run_partner(w, n);
    if (strcmp(kind, "partnerack") == 0) return run_partnerack(w, n);
    if (strcmp(kind, "usend") == 0) return run_usend(w, n);
    if (strcmp(kind, "bsendrecv") == 0) return run_bsendrecv(w, n);
    if (strcmp(kind, "tag") == 0) return run_tag(w, n, 0);
    if (strcmp(kind, "noderender") == 0) return run_tag(w, n, 1);
    if (strcmp(kind, "value") == 0) return run_value(w, n);
    if (strcmp(kind, "tagvalue") == 0) return run_tagvalue(w, n);
    if (strcmp(kind, "tagencode") == 0) return run_tagencode(w, n);
    if (strcmp(kind, "routedtsap") == 0) return run_routedtsap(w, n);
    if (strcmp(kind, "diagbuf") == 0) return run_diagbuf(w, n);
    if (strcmp(kind, "szlrecord") == 0) return run_szlrecord(w, n);
    if (strcmp(kind, "dbspec") == 0) return run_dbspec(w, n);
    if (strcmp(kind, "optimize") == 0) return run_optimize(w, n);
    return run_ppi_kind(w, n);
}
