#include "s7/iso.h"

#include <ctype.h>
#include <string.h>

#include "buffer.h"

s7_status s7_encode_tpkt(const uint8_t *payload, size_t size, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (size + 4 < 7 || size + 4 > 65535) return S7_ERR_RANGE;
    s7_buf buf;
    s7_buf_init(&buf);
    s7_buf_u8(&buf, 3);
    s7_buf_u8(&buf, 0);
    s7_buf_u16(&buf, (uint16_t)(size + 4));
    s7_buf_append(&buf, payload, size);
    return s7_buf_take(&buf, out);
}

s7_status s7_tpkt_length(const uint8_t *data, size_t size, size_t *length) {
    if (size < 4) return S7_ERR_TRUNCATED;
    if (data[0] != 3) return S7_ERR_PROTOCOL;
    *length = s7_get_u16(data + 2);
    if (*length < 7) return S7_ERR_PROTOCOL;
    return S7_OK;
}

void s7_encode_routed_calling_tsap(uint16_t local_tsap, uint8_t out[28]) {
    memset(out, 0, 28);
    out[0] = 1;
    out[3] = 2;
    s7_put_u16(out + 26, local_tsap);
}

s7_status s7_encode_routed_called_tsap(const s7_routing_target *t, uint8_t out[28]) {
    if (t->address_length < 1 || t->address_length > 16) return S7_ERR_ARGUMENT;
    memset(out, 0, 28);
    out[0] = 1;
    out[1] = 6;
    out[2] = (uint8_t)t->address_length;
    out[3] = 2;
    s7_put_u16(out + 4, t->subnet_first);
    s7_put_u16(out + 8, t->subnet_second);
    memcpy(out + 10, t->address, t->address_length);
    s7_put_u16(out + 26, t->tsap);
    return S7_OK;
}

s7_status s7_decode_routed_called_tsap(const uint8_t *d, size_t size, s7_routing_target *t) {
    if (size != 28) return size < 28 ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
    if (d[0] != 1 || d[1] != 6 || d[3] != 2 || d[6] != 0 || d[7] != 0) return S7_ERR_MALFORMED;
    size_t n = d[2];
    if (n < 1 || n > 16) return S7_ERR_MALFORMED;
    for (size_t i = n; i < 16; i++)
        if (d[10 + i] != 0) return S7_ERR_MALFORMED;
    memset(t, 0, sizeof *t);
    t->subnet_first = s7_get_u16(d + 4);
    t->subnet_second = s7_get_u16(d + 8);
    memcpy(t->address, d + 10, n);
    t->address_length = n;
    t->tsap = s7_get_u16(d + 26);
    return S7_OK;
}

s7_status s7_encode_cotp_cr(uint16_t source_reference, uint16_t local_tsap, const uint8_t *remote_tsap,
                            size_t remote_tsap_size, uint8_t tpdu_size, const s7_routing_target *routing,
                            s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    uint8_t calling[28], called[28];
    size_t calling_size = 2, called_size = remote_tsap_size;
    if (routing != NULL) {
        s7_encode_routed_calling_tsap(local_tsap, calling);
        S7_TRY(s7_encode_routed_called_tsap(routing, called));
        calling_size = called_size = 28;
    } else {
        if (remote_tsap == NULL || remote_tsap_size == 0 || remote_tsap_size > 28) return S7_ERR_ARGUMENT;
        s7_put_u16(calling, local_tsap);
        memcpy(called, remote_tsap, remote_tsap_size);
    }
    size_t total = 6 + 2 + calling_size + 2 + called_size + 3;
    s7_buf buf;
    s7_buf_init(&buf);
    s7_buf_u8(&buf, (uint8_t)total);
    s7_buf_u8(&buf, S7_COTP_CR);
    s7_buf_u16(&buf, 0);
    s7_buf_u16(&buf, source_reference);
    s7_buf_u8(&buf, 0);
    s7_buf_u8(&buf, 0xc1);
    s7_buf_u8(&buf, (uint8_t)calling_size);
    s7_buf_append(&buf, calling, calling_size);
    s7_buf_u8(&buf, 0xc2);
    s7_buf_u8(&buf, (uint8_t)called_size);
    s7_buf_append(&buf, called, called_size);
    s7_buf_u8(&buf, 0xc0);
    s7_buf_u8(&buf, 1);
    s7_buf_u8(&buf, tpdu_size);
    return s7_buf_take(&buf, out);
}

s7_status s7_decode_cotp_cc(const uint8_t *d, size_t size, uint16_t *peer_reference, size_t *tpdu_size) {
    if (size < 7) return S7_ERR_PROTOCOL;
    if (d[1] != S7_COTP_CC) return S7_ERR_PROTOCOL;
    *peer_reference = s7_get_u16(d + 4);
    size_t offset = 7;
    while (offset + 2 <= size) {
        uint8_t code = d[offset], length = d[offset + 1];
        if (offset + 2 + length > size) break;
        const uint8_t *value = d + offset + 2;
        if (code == 0xc0) {
            if (length == 1 && value[0] >= 7 && value[0] <= 13) *tpdu_size = (size_t)1 << value[0];
            else if (length == 2 && s7_get_u16(value) >= 128 && s7_get_u16(value) <= 8192) *tpdu_size = s7_get_u16(value);
        }
        offset += 2 + (size_t)length;
    }
    return S7_OK;
}

s7_status s7_parse_subnet_id(const char *text, uint16_t *first, uint16_t *second) {
    unsigned long parts[2] = {0, 0};
    const char *p = text;
    for (int k = 0; k < 2; k++) {
        while (*p == ' ' || *p == '\t') p++;
        int digits = 0;
        while (isxdigit((unsigned char)*p) && digits < 5) {
            int c = tolower((unsigned char)*p);
            parts[k] = parts[k] * 16 + (unsigned long)(c <= '9' ? c - '0' : c - 'a' + 10);
            p++;
            digits++;
        }
        if (digits < 1 || digits > 4) return S7_ERR_ARGUMENT;
        while (*p == ' ' || *p == '\t') p++;
        if (k == 0) {
            if (*p != '-') return S7_ERR_ARGUMENT;
            p++;
        }
    }
    if (*p != '\0') return S7_ERR_ARGUMENT;
    *first = (uint16_t)parts[0];
    *second = (uint16_t)parts[1];
    return S7_OK;
}

uint16_t s7_rack_slot_tsap(unsigned connection_type, unsigned rack, unsigned slot) {
    return (uint16_t)((connection_type << 8) | (rack << 5) | slot);
}

s7_status s7_encode_cotp_dt(const uint8_t *data, size_t size, s7_bytes *out) {
    s7_buf buf;
    s7_buf_init(&buf);
    s7_buf_u8(&buf, 2);
    s7_buf_u8(&buf, S7_COTP_DT);
    s7_buf_u8(&buf, 0x80);
    s7_buf_append(&buf, data, size);
    return s7_buf_take(&buf, out);
}

s7_status s7_decode_cotp_dt(const uint8_t *d, size_t size, const uint8_t **data, size_t *data_size, bool *last) {
    if (size < 3) return S7_ERR_PROTOCOL;
    if (d[0] != 2 || (d[2] & 0x7f) != 0 || d[1] != S7_COTP_DT) return S7_ERR_PROTOCOL;
    *data = d + 3;
    *data_size = size - 3;
    *last = (d[2] & 0x80) != 0;
    return S7_OK;
}
