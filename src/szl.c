#include "s7/szl.h"

#include <string.h>

#include "buffer.h"

/* A c_char field: the bytes [a, b) up to the first zero byte, when the data reaches b. */
static void text_field(const uint8_t *d, size_t size, size_t a, size_t b, char *out) {
    out[0] = '\0';
    if (b > size) return;
    size_t n = 0;
    while (a + n < b && d[a + n] != 0) {
        out[n] = (char)d[a + n];
        n++;
    }
    out[n] = '\0';
}

void s7_parse_cpu_info(const uint8_t *d, size_t size, s7_cpu_info *info) {
    text_field(d, size, 6, 30, info->as_name);
    text_field(d, size, 40, 64, info->module_name);
    text_field(d, size, 108, 134, info->copyright);
    text_field(d, size, 142, 166, info->serial_number);
    text_field(d, size, 176, 208, info->module_type_name);
}

s7_status s7_parse_cpu_state(const uint8_t *d, size_t size, s7_cpu_status *status) {
    if (size < 8) return S7_ERR_TRUNCATED;
    uint8_t mode = d[7];
    *status = mode == 0 ? S7_CPU_STATUS_UNKNOWN : (mode & 0x0f) == 8 ? S7_CPU_STATUS_RUN : S7_CPU_STATUS_STOP;
    return S7_OK;
}

const char *s7_cpu_status_string(s7_cpu_status status) {
    switch (status) {
    case S7_CPU_STATUS_RUN: return "S7CpuStatusRun";
    case S7_CPU_STATUS_STOP: return "S7CpuStatusStop";
    default: return "S7CpuStatusUnknown";
    }
}

void s7_parse_cp_info(const uint8_t *d, size_t size, s7_cp_info *info) {
    memset(info, 0, sizeof *info);
    if (size >= 8) info->max_pdu_length = s7_get_u16(d + 6);
    if (size >= 10) info->max_connections = s7_get_u16(d + 8);
    if (size >= 14) info->max_mpi_rate = s7_get_u32(d + 10);
    if (size >= 18) info->max_bus_rate = s7_get_u32(d + 14);
}

void s7_parse_protection(const uint8_t *d, size_t size, s7_protection *p) {
    memset(p, 0, sizeof *p);
    if (size >= 8) p->sch_schal = s7_get_u16(d + 6);
    if (size >= 10) p->sch_par = s7_get_u16(d + 8);
    if (size >= 12) p->sch_rel = s7_get_u16(d + 10);
    if (size >= 14) p->bart_sch = s7_get_u16(d + 12);
    if (size >= 16) p->anl_sch = s7_get_u16(d + 14);
}

/* The order code text: [a, b) with trailing zeros and spaces removed, up to the first zero. */
static void code_field(const uint8_t *d, size_t a, size_t b, char *out) {
    while (b > a && (d[b - 1] == 0 || d[b - 1] == 0x20)) b--;
    size_t n = 0;
    while (a + n < b && d[a + n] != 0 && n < 20) {
        out[n] = (char)d[a + n];
        n++;
    }
    out[n] = '\0';
}

void s7_parse_order_code(const uint8_t *d, size_t size, s7_order_code *oc) {
    memset(oc, 0, sizeof *oc);
    if (size < 4) return;
    size_t len = s7_get_u16(d), ndr = s7_get_u16(d + 2);
    if (len < 22 || ndr < 1 || 4 + len * ndr > size) return;
    int found = 0, has7 = 0;
    for (size_t i = 0; i < ndr; i++) {
        const uint8_t *r = d + 4 + i * len;
        unsigned id = s7_get_u16(r);
        if (id == 1 && len >= 22) {
            found = 1;
            code_field(r, 2, 22, oc->code);
            if (len >= 26 && !has7 && (r[23] != 0 || r[24] != 0)) {
                oc->v1 = r[23];
                oc->v2 = r[24];
                oc->v3 = r[25];
            }
        } else if (id == 2 && len >= 26 && oc->v1 == 0 && !has7) {
            found = 1;
            oc->v1 = r[23];
            oc->v2 = r[24];
            oc->v3 = r[25];
        } else if (id == 7 && len >= 28) {
            found = 1;
            has7 = 1;
            oc->v1 = r[len - 3];
            oc->v2 = r[len - 2];
            oc->v3 = r[len - 1];
        } else if (id == 0x81) {
            found = 1;
        }
    }
    if (found) return;
    const uint8_t *p = d + 4;
    size_t n = size - 4;
    for (size_t m = 0; m + 4 <= n; m++) {
        if (memcmp(p + m, "6ES7", 4) != 0) continue;
        if (m + 20 <= n) code_field(p, m, m + 20, oc->code);
        if (m + 24 <= n) {
            oc->v1 = p[m + 21];
            oc->v2 = p[m + 22];
            oc->v3 = p[m + 23];
        }
        return;
    }
}

s7_status s7_parse_diagnostic_buffer(const s7_szl *szl, s7_diag_entry *entries, size_t *count) {
    *count = 0;
    if ((size_t)szl->record_length * szl->record_count != szl->size) return S7_ERR_MALFORMED;
    if ((szl->id & 0xff) != 0xa0 || szl->record_length != 20) return S7_ERR_MALFORMED;
    for (size_t i = 0; i < szl->record_count; i++) {
        const uint8_t *r = szl->data + 20 * i;
        entries[i].event_id = s7_get_u16(r);
        memcpy(entries[i].info, r + 2, 10);
        memcpy(entries[i].timestamp, r + 12, 8);
    }
    *count = szl->record_count;
    return S7_OK;
}
