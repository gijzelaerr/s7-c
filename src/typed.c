/* Typed DB access, process-image forcing and the STRING/WSTRING codecs (s7/typed.h). */
#include "s7/typed.h"

#include <stdlib.h>
#include <string.h>

/* --- STRING and WSTRING codecs ---------------------------------------------------------------------------- */

s7_status s7_encode_string(const uint8_t *chars, size_t length, size_t max_length, uint8_t *out, size_t out_size) {
    if (max_length > 254 || length > max_length || (length > 0 && !chars)) return S7_ERR_ARGUMENT;
    if (!out || out_size < 2 + max_length) return S7_ERR_RANGE;
    out[0] = (uint8_t)max_length;
    out[1] = (uint8_t)length;
    if (length > 0) memcpy(out + 2, chars, length);
    memset(out + 2 + length, ' ', max_length - length);
    return S7_OK;
}

s7_status s7_decode_string(const uint8_t *data, size_t size, const uint8_t **chars, size_t *length) {
    if (!chars || !length) return S7_ERR_ARGUMENT;
    if (!data || size < 2) return S7_ERR_TRUNCATED;
    if (data[1] > data[0] || data[0] > 254) return S7_ERR_MALFORMED;
    if (size - 2 < data[1]) return S7_ERR_TRUNCATED;
    *chars = data + 2;
    *length = data[1];
    return S7_OK;
}

s7_status s7_encode_wstring(const uint16_t *units, size_t length, size_t max_length, uint8_t *out,
                            size_t out_size) {
    if (max_length > 16382 || length > max_length || (length > 0 && !units)) return S7_ERR_ARGUMENT;
    for (size_t i = 0; i < length; i++)
        if (units[i] >= 0xD800 && units[i] <= 0xDFFF) return S7_ERR_ARGUMENT;
    if (!out || out_size < 4 + 2 * max_length) return S7_ERR_RANGE;
    out[0] = (uint8_t)(max_length >> 8);
    out[1] = (uint8_t)max_length;
    out[2] = (uint8_t)(length >> 8);
    out[3] = (uint8_t)length;
    for (size_t i = 0; i < length; i++) {
        out[4 + 2 * i] = (uint8_t)(units[i] >> 8);
        out[5 + 2 * i] = (uint8_t)units[i];
    }
    memset(out + 4 + 2 * length, 0, 2 * (max_length - length));
    return S7_OK;
}

s7_status s7_decode_wstring(const uint8_t *data, size_t size, uint16_t *units, size_t capacity, size_t *length) {
    if (!length || (capacity > 0 && !units)) return S7_ERR_ARGUMENT;
    if (!data || size < 4) return S7_ERR_TRUNCATED;
    size_t max = (size_t)data[0] << 8 | data[1], n = (size_t)data[2] << 8 | data[3];
    if (n > max || max > 16382) return S7_ERR_MALFORMED;
    if ((size - 4) / 2 < n) return S7_ERR_TRUNCATED;
    if (capacity < n) return S7_ERR_RANGE;
    for (size_t i = 0; i < n; i++) units[i] = (uint16_t)(data[4 + 2 * i] << 8 | data[5 + 2 * i]);
    *length = n;
    return S7_OK;
}

/* --- typed DB access -------------------------------------------------------------------------------------- */

static uint32_t be32(const uint8_t *b) {
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static void put_be32(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)(v >> 24);
    b[1] = (uint8_t)(v >> 16);
    b[2] = (uint8_t)(v >> 8);
    b[3] = (uint8_t)v;
}

s7_status s7_client_db_read_bool(s7_client *c, uint16_t db, uint32_t byte_offset, unsigned bit, bool *value) {
    if (bit > 7 || !value) return S7_ERR_ARGUMENT;
    uint8_t b;
    s7_status st = s7_client_db_read(c, db, byte_offset, &b, 1);
    if (st == S7_OK) *value = (b >> bit & 1) != 0;
    return st;
}

s7_status s7_client_db_write_bool(s7_client *c, uint16_t db, uint32_t byte_offset, unsigned bit, bool value) {
    if (bit > 7) return S7_ERR_ARGUMENT;
    uint8_t b;
    s7_status st = s7_client_db_read(c, db, byte_offset, &b, 1);
    if (st != S7_OK) return st;
    b = (uint8_t)(value ? b | 1u << bit : b & ~(1u << bit));
    return s7_client_db_write(c, db, byte_offset, &b, 1);
}

s7_status s7_client_db_read_byte(s7_client *c, uint16_t db, uint32_t offset, uint8_t *value) {
    if (!value) return S7_ERR_ARGUMENT;
    return s7_client_db_read(c, db, offset, value, 1);
}

s7_status s7_client_db_write_byte(s7_client *c, uint16_t db, uint32_t offset, uint8_t value) {
    return s7_client_db_write(c, db, offset, &value, 1);
}

s7_status s7_client_db_read_uint(s7_client *c, uint16_t db, uint32_t offset, uint16_t *value) {
    if (!value) return S7_ERR_ARGUMENT;
    uint8_t b[2];
    s7_status st = s7_client_db_read(c, db, offset, b, 2);
    if (st == S7_OK) *value = (uint16_t)(b[0] << 8 | b[1]);
    return st;
}

s7_status s7_client_db_write_uint(s7_client *c, uint16_t db, uint32_t offset, uint16_t value) {
    uint8_t b[2] = {(uint8_t)(value >> 8), (uint8_t)value};
    return s7_client_db_write(c, db, offset, b, 2);
}

s7_status s7_client_db_read_int(s7_client *c, uint16_t db, uint32_t offset, int16_t *value) {
    if (!value) return S7_ERR_ARGUMENT;
    uint16_t u;
    s7_status st = s7_client_db_read_uint(c, db, offset, &u);
    if (st == S7_OK) *value = (int16_t)u;
    return st;
}

s7_status s7_client_db_write_int(s7_client *c, uint16_t db, uint32_t offset, int16_t value) {
    return s7_client_db_write_uint(c, db, offset, (uint16_t)value);
}

s7_status s7_client_db_read_word(s7_client *c, uint16_t db, uint32_t offset, uint16_t *value) {
    return s7_client_db_read_uint(c, db, offset, value);
}

s7_status s7_client_db_write_word(s7_client *c, uint16_t db, uint32_t offset, uint16_t value) {
    return s7_client_db_write_uint(c, db, offset, value);
}

s7_status s7_client_db_read_udint(s7_client *c, uint16_t db, uint32_t offset, uint32_t *value) {
    if (!value) return S7_ERR_ARGUMENT;
    uint8_t b[4];
    s7_status st = s7_client_db_read(c, db, offset, b, 4);
    if (st == S7_OK) *value = be32(b);
    return st;
}

s7_status s7_client_db_write_udint(s7_client *c, uint16_t db, uint32_t offset, uint32_t value) {
    uint8_t b[4];
    put_be32(b, value);
    return s7_client_db_write(c, db, offset, b, 4);
}

s7_status s7_client_db_read_dint(s7_client *c, uint16_t db, uint32_t offset, int32_t *value) {
    if (!value) return S7_ERR_ARGUMENT;
    uint32_t u;
    s7_status st = s7_client_db_read_udint(c, db, offset, &u);
    if (st == S7_OK) *value = (int32_t)u;
    return st;
}

s7_status s7_client_db_write_dint(s7_client *c, uint16_t db, uint32_t offset, int32_t value) {
    return s7_client_db_write_udint(c, db, offset, (uint32_t)value);
}

s7_status s7_client_db_read_dword(s7_client *c, uint16_t db, uint32_t offset, uint32_t *value) {
    return s7_client_db_read_udint(c, db, offset, value);
}

s7_status s7_client_db_write_dword(s7_client *c, uint16_t db, uint32_t offset, uint32_t value) {
    return s7_client_db_write_udint(c, db, offset, value);
}

s7_status s7_client_db_read_real(s7_client *c, uint16_t db, uint32_t offset, float *value) {
    if (!value) return S7_ERR_ARGUMENT;
    uint32_t u;
    s7_status st = s7_client_db_read_udint(c, db, offset, &u);
    if (st == S7_OK) memcpy(value, &u, sizeof u);
    return st;
}

s7_status s7_client_db_write_real(s7_client *c, uint16_t db, uint32_t offset, float value) {
    uint32_t u;
    memcpy(&u, &value, sizeof u);
    return s7_client_db_write_udint(c, db, offset, u);
}

s7_status s7_client_db_read_lreal(s7_client *c, uint16_t db, uint32_t offset, double *value) {
    if (!value) return S7_ERR_ARGUMENT;
    uint8_t b[8];
    s7_status st = s7_client_db_read(c, db, offset, b, 8);
    if (st != S7_OK) return st;
    uint64_t u = (uint64_t)be32(b) << 32 | be32(b + 4);
    memcpy(value, &u, sizeof u);
    return S7_OK;
}

s7_status s7_client_db_write_lreal(s7_client *c, uint16_t db, uint32_t offset, double value) {
    uint64_t u;
    memcpy(&u, &value, sizeof u);
    uint8_t b[8];
    put_be32(b, (uint32_t)(u >> 32));
    put_be32(b + 4, (uint32_t)u);
    return s7_client_db_write(c, db, offset, b, 8);
}

s7_status s7_client_db_read_string(s7_client *c, uint16_t db, uint32_t offset, uint8_t *chars, size_t capacity,
                                   size_t *length) {
    if (!length || (capacity > 0 && !chars)) return S7_ERR_ARGUMENT;
    uint8_t data[2 + 255];
    s7_status st = s7_client_db_read(c, db, offset, data, 2);
    if (st != S7_OK) return st;
    size_t size = 2 + (size_t)data[0]; /* the second reply may declare another length */
    st = s7_client_db_read(c, db, offset, data, size);
    if (st != S7_OK) return st;
    const uint8_t *text;
    size_t n;
    st = s7_decode_string(data, size, &text, &n);
    if (st != S7_OK) return st;
    if (n > capacity) return S7_ERR_RANGE;
    if (n > 0) memcpy(chars, text, n);
    *length = n;
    return S7_OK;
}

s7_status s7_client_db_write_string(s7_client *c, uint16_t db, uint32_t offset, const uint8_t *chars, size_t length,
                                    size_t max_length) {
    uint8_t data[2 + 254];
    s7_status st = s7_encode_string(chars, length, max_length, data, sizeof data);
    if (st != S7_OK) return st;
    return s7_client_db_write(c, db, offset, data, 2 + max_length);
}

s7_status s7_client_db_read_wstring(s7_client *c, uint16_t db, uint32_t offset, uint16_t *units, size_t capacity,
                                    size_t *length) {
    if (!length || (capacity > 0 && !units)) return S7_ERR_ARGUMENT;
    uint8_t header[4];
    s7_status st = s7_client_db_read(c, db, offset, header, 4);
    if (st != S7_OK) return st;
    size_t size = 4 + 2 * ((size_t)header[0] << 8 | header[1]);
    uint8_t *data = malloc(size);
    if (!data) return S7_ERR_NO_MEMORY;
    st = s7_client_db_read(c, db, offset, data, size);
    if (st == S7_OK) st = s7_decode_wstring(data, size, units, capacity, length);
    free(data);
    return st;
}

s7_status s7_client_db_write_wstring(s7_client *c, uint16_t db, uint32_t offset, const uint16_t *units,
                                     size_t length, size_t max_length) {
    if (max_length > 16382) return S7_ERR_ARGUMENT;
    size_t size = 4 + 2 * max_length;
    uint8_t *data = malloc(size);
    if (!data) return S7_ERR_NO_MEMORY;
    s7_status st = s7_encode_wstring(units, length, max_length, data, size);
    if (st == S7_OK) st = s7_client_db_write(c, db, offset, data, size);
    free(data);
    return st;
}

/* --- forcing ---------------------------------------------------------------------------------------------- */

s7_status s7_client_force_bit(s7_client *c, s7_area area, uint32_t byte_offset, unsigned bit, bool value) {
    if ((area != S7_AREA_PE && area != S7_AREA_PA) || bit > 7) return S7_ERR_ARGUMENT;
    uint8_t b;
    s7_status st = s7_client_read_area(c, area, 0, byte_offset, S7_WL_BYTE, 1, &b, 1);
    if (st != S7_OK) return st;
    b = (uint8_t)(value ? b | 1u << bit : b & ~(1u << bit));
    return s7_client_write_area(c, area, 0, byte_offset, S7_WL_BYTE, &b, 1);
}

s7_status s7_client_cancel_force(s7_client *c, s7_area area, uint32_t byte_offset, unsigned bit) {
    return s7_client_force_bit(c, area, byte_offset, bit, false);
}

s7_status s7_parse_process_image_partitions(const uint8_t *payload, size_t size, s7_process_image_partition **records,
                                            size_t *count) {
    if (!records || !count) return S7_ERR_ARGUMENT;
    *records = NULL;
    *count = 0;
    if (!payload || size < 4) return S7_ERR_TRUNCATED;
    unsigned length = (unsigned)(payload[0] << 8 | payload[1]);
    size_t n = (size_t)(payload[2] << 8 | payload[3]);
    if (length != 4) return S7_ERR_MALFORMED;
    if (size - 4 < 4 * n) return S7_ERR_TRUNCATED;
    if (n == 0) return S7_OK;
    s7_process_image_partition *r = calloc(n, sizeof *r);
    if (!r) return S7_ERR_NO_MEMORY;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *p = payload + 4 + 4 * i;
        r[i].partition = p[0];
        r[i].usage = p[1];
        r[i].ob = p[2];
    }
    *records = r;
    *count = n;
    return S7_OK;
}

static s7_status read_partitions(s7_client *c, uint16_t id, uint16_t index, s7_process_image_partition **records,
                                 size_t *count) {
    if (!records || !count) return S7_ERR_ARGUMENT;
    *records = NULL;
    *count = 0;
    s7_bytes payload = {NULL, 0};
    s7_status st = s7_client_read_szl(c, id, index, &payload);
    if (st != S7_OK) return st;
    st = s7_parse_process_image_partitions(payload.data, payload.size, records, count);
    s7_bytes_free(&payload);
    return st;
}

s7_status s7_client_read_process_image_partitions(s7_client *c, s7_process_image_partition **records, size_t *count) {
    return read_partitions(c, 0x0025, 0, records, count);
}

s7_status s7_client_read_ob_process_image_partitions(s7_client *c, uint16_t ob, s7_process_image_partition **records,
                                                     size_t *count) {
    return read_partitions(c, 0x0225, ob, records, count);
}
