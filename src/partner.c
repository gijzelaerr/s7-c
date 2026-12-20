#include "s7/partner.h"

#include <stdlib.h>
#include <string.h>

#include "buffer.h"

static uint16_t be16(const uint8_t *p) { return (uint16_t)((unsigned)p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }

static const uint8_t bsend_params[] = {0x00, 0x01, 0x12, 0x08, 0x12, 0x46, 0x01};
static const uint8_t var_spec[] = {0x12, 0x06, 0x13, 0x00};

s7_status s7_encode_bsend(const s7_bsend_unit *u, s7_bytes *out) {
    if (!u || !out || (u->payload_size && !u->payload)) return S7_ERR_ARGUMENT;
    if (u->has_block_length != (u->sequence == 0)) return S7_ERR_ARGUMENT;
    size_t spec = 8 + (u->has_block_length ? 2u : 0u);
    if (u->payload_size + spec + 4 > 0xFFFF) return S7_ERR_RANGE;
    s7_buf b;
    s7_buf_init(&b);
    static const uint8_t head[] = {0x32, 0x07, 0x00, 0x00};
    s7_buf_append(&b, head, sizeof head);
    s7_buf_u16(&b, u->pdu_ref);
    s7_buf_u16(&b, 12);
    s7_buf_u16(&b, (uint16_t)(4 + spec + u->payload_size));
    s7_buf_append(&b, bsend_params, sizeof bsend_params);
    s7_buf_u8(&b, u->sequence);
    s7_buf_u8(&b, u->du_ref);
    s7_buf_u8(&b, u->last ? 0x00 : 0x01);
    s7_buf_u16(&b, 0);
    s7_buf_u8(&b, 0xFF);
    s7_buf_u8(&b, 0x09);
    s7_buf_u16(&b, (uint16_t)(spec + u->payload_size));
    s7_buf_append(&b, var_spec, sizeof var_spec);
    s7_buf_u32(&b, u->r_id);
    if (u->has_block_length) s7_buf_u16(&b, u->block_length);
    s7_buf_append(&b, u->payload, u->payload_size);
    return s7_buf_take(&b, out);
}

s7_status s7_decode_bsend(const uint8_t *d, size_t n, s7_bsend_unit *u) {
    if (!d || !u) return S7_ERR_ARGUMENT;
    if (n < 10 || d[0] != 0x32 || d[1] != 0x07 || d[2] != 0 || d[3] != 0) return S7_ERR_MALFORMED;
    if (be16(d + 6) != 12) return S7_ERR_MALFORMED;
    size_t data_length = be16(d + 8);
    if (n - 10 != 12 + data_length) return S7_ERR_MALFORMED;
    const uint8_t *r = d + 10;
    if (n - 10 < 24 || memcmp(r, bsend_params, sizeof bsend_params) != 0 || r[10] != 0 || r[11] != 0 ||
        r[12] != 0xFF || r[13] != 0x09 || memcmp(r + 16, var_spec, sizeof var_spec) != 0)
        return S7_ERR_MALFORMED;
    if ((size_t)be16(r + 14) + 4 != data_length) return S7_ERR_MALFORMED;
    if (r[9] > 1) return S7_ERR_MALFORMED;
    u->pdu_ref = be16(d + 4);
    u->sequence = r[7];
    u->du_ref = r[8];
    u->last = r[9] == 0;
    u->r_id = be32(r + 20);
    const uint8_t *tail = r + 24;
    size_t tail_size = n - 10 - 24;
    if (u->sequence == 0) {
        if (tail_size < 2) return S7_ERR_MALFORMED;
        u->has_block_length = true;
        u->block_length = be16(tail);
        tail += 2;
        tail_size -= 2;
    } else {
        u->has_block_length = false;
        u->block_length = 0;
    }
    u->payload = tail;
    u->payload_size = tail_size;
    return S7_OK;
}

static const uint8_t ack_params[] = {0x00, 0x01, 0x12, 0x08, 0x12, 0x86, 0x01};

s7_status s7_encode_partner_ack(const s7_partner_ack *a, s7_bytes *out) {
    if (!a || !out) return S7_ERR_ARGUMENT;
    s7_buf b;
    s7_buf_init(&b);
    static const uint8_t head[] = {0x32, 0x07, 0x00, 0x00};
    s7_buf_append(&b, head, sizeof head);
    s7_buf_u16(&b, a->pdu_ref);
    s7_buf_u16(&b, 12);
    s7_buf_u16(&b, 4);
    s7_buf_append(&b, ack_params, sizeof ack_params);
    s7_buf_u8(&b, a->sequence);
    s7_buf_u16(&b, 0);
    s7_buf_u16(&b, a->error_code);
    s7_buf_u32(&b, 0x0A000000u);
    return s7_buf_take(&b, out);
}

s7_status s7_decode_partner_ack(const uint8_t *d, size_t n, s7_partner_ack *a) {
    if (!d || !a) return S7_ERR_ARGUMENT;
    static const uint8_t head[] = {0x32, 0x07, 0x00, 0x00};
    static const uint8_t lengths[] = {0x00, 0x0C, 0x00, 0x04};
    static const uint8_t trailer[] = {0x0A, 0x00, 0x00, 0x00};
    if (n != 26 || memcmp(d, head, 4) != 0 || memcmp(d + 6, lengths, 4) != 0 ||
        memcmp(d + 10, ack_params, sizeof ack_params) != 0 || d[18] != 0 || d[19] != 0 || memcmp(d + 22, trailer, 4) != 0)
        return S7_ERR_MALFORMED;
    a->pdu_ref = be16(d + 4);
    a->sequence = d[17];
    a->error_code = be16(d + 20);
    return S7_OK;
}

s7_status s7_encode_usend(const s7_usend_frame *f, s7_bytes *out) {
    if (!f || !out || f->count < 1 || f->count > S7_USEND_MAX_ITEMS) return S7_ERR_ARGUMENT;
    size_t data = 4;
    for (size_t i = 0; i < f->count; i++) {
        if (f->sizes[i] && !f->items[i]) return S7_ERR_ARGUMENT;
        if (f->sizes[i] >= 8192) return S7_ERR_RANGE;
        data += 4 + f->sizes[i] + (i + 1 < f->count ? f->sizes[i] % 2 : 0);
    }
    if (data > 0xFFFF) return S7_ERR_RANGE;
    s7_buf b;
    s7_buf_init(&b);
    static const uint8_t head[] = {0x32, 0x07, 0x00, 0x00};
    static const uint8_t params[] = {0x00, 0x01, 0x12, 0x06, 0x13, 0x00};
    s7_buf_append(&b, head, sizeof head);
    s7_buf_u16(&b, f->pdu_ref);
    s7_buf_u16(&b, 10);
    s7_buf_u16(&b, (uint16_t)data);
    s7_buf_append(&b, params, sizeof params);
    s7_buf_u32(&b, f->r_id);
    s7_buf_u8(&b, 0xFF);
    s7_buf_u8(&b, 0x02);
    s7_buf_u16(&b, (uint16_t)f->count);
    for (size_t i = 0; i < f->count; i++) {
        s7_buf_u16(&b, 0x0004);
        s7_buf_u16(&b, (uint16_t)(f->sizes[i] * 8));
        s7_buf_append(&b, f->items[i], f->sizes[i]);
        if (i + 1 < f->count && f->sizes[i] % 2) s7_buf_u8(&b, 0);
    }
    return s7_buf_take(&b, out);
}

s7_status s7_decode_usend(const uint8_t *d, size_t n, s7_usend_frame *f) {
    if (!d || !f) return S7_ERR_ARGUMENT;
    static const uint8_t head[] = {0x32, 0x07, 0x00, 0x00};
    static const uint8_t params[] = {0x00, 0x01, 0x12, 0x06, 0x13, 0x00};
    if (n < 24 || memcmp(d, head, 4) != 0 || memcmp(d + 10, params, sizeof params) != 0 || d[20] != 0xFF ||
        d[21] != 0x02)
        return S7_ERR_MALFORMED;
    if (be16(d + 6) != 10) return S7_ERR_MALFORMED;
    if ((n - 24) + 4 != be16(d + 8)) return S7_ERR_MALFORMED;
    size_t count = be16(d + 22);
    if (count < 1 || count > S7_USEND_MAX_ITEMS) return S7_ERR_MALFORMED;
    f->pdu_ref = be16(d + 4);
    f->r_id = be32(d + 16);
    f->count = count;
    size_t at = 24;
    for (size_t i = 0; i < count; i++) {
        if (n - at < 4 || d[at] != 0x00 || d[at + 1] != 0x04) return S7_ERR_MALFORMED;
        size_t bits = be16(d + at + 2);
        if (bits % 8) return S7_ERR_MALFORMED;
        size_t len = bits / 8;
        at += 4;
        if (n - at < len) return S7_ERR_MALFORMED;
        f->items[i] = d + at;
        f->sizes[i] = len;
        at += len;
        if (i + 1 == count) {
            if (at != n) return S7_ERR_MALFORMED;
        } else if (len % 2) {
            if (at >= n || d[at] != 0) return S7_ERR_MALFORMED;
            at++;
        }
    }
    return S7_OK;
}

size_t s7_bsend_first_capacity(uint16_t pdu_size) { return pdu_size > 36 ? (size_t)pdu_size - 36 : 0; }
size_t s7_bsend_rest_capacity(uint16_t pdu_size) { return pdu_size > 34 ? (size_t)pdu_size - 34 : 0; }

void s7_bsend_receiver_init(s7_bsend_receiver *r, uint64_t counter) {
    memset(r, 0, sizeof *r);
    r->counter = counter;
}

void s7_bsend_receiver_free(s7_bsend_receiver *r) {
    free(r->data);
    r->data = NULL;
    r->size = r->capacity = 0;
}

static s7_status append(s7_bsend_receiver *r, const uint8_t *p, size_t n) {
    if (r->size + n > r->capacity) {
        size_t cap = r->capacity ? r->capacity : 256;
        while (cap < r->size + n) cap *= 2;
        uint8_t *grown = realloc(r->data, cap);
        if (!grown) return S7_ERR_NO_MEMORY;
        r->data = grown;
        r->capacity = cap;
    }
    if (n) memcpy(r->data + r->size, p, n);
    r->size += n;
    return S7_OK;
}

s7_status s7_bsend_receiver_feed(s7_bsend_receiver *r, const s7_bsend_unit *u, uint8_t *ack_sequence,
                                 s7_bsend_progress *progress) {
    if (!r || !u || !ack_sequence || !progress || (u->payload_size && !u->payload)) return S7_ERR_ARGUMENT;
    if (u->sequence == 0) {
        uint64_t next = (r->counter + 1) % 256;
        r->counter = next == 0 ? 1 : next;
        r->total = u->has_block_length ? u->block_length : 0;
        *ack_sequence = (uint8_t)r->counter;
    } else {
        *ack_sequence = u->sequence;
    }
    if (u->last) {
        if (r->fragmented) {
            size_t before = r->size;
            if (before + u->payload_size > S7_BSEND_MAX_BLOCK || r->total != before + u->payload_size)
                return S7_ERR_PROTOCOL;
            S7_TRY(append(r, u->payload, u->payload_size));
        } else {
            /* One data unit: python-snap7 checks no announced length here. */
            if (u->payload_size > S7_BSEND_MAX_BLOCK) return S7_ERR_PROTOCOL;
            r->size = 0;
            S7_TRY(append(r, u->payload, u->payload_size));
        }
        *progress = S7_BSEND_BLOCK;
        return S7_OK;
    }
    if (r->size + u->payload_size > S7_BSEND_MAX_BLOCK || r->size + u->payload_size > r->total) return S7_ERR_PROTOCOL;
    S7_TRY(append(r, u->payload, u->payload_size));
    r->fragmented = true;
    *progress = S7_BSEND_INCOMPLETE;
    return S7_OK;
}

s7_status s7_bsend_receiver_take(s7_bsend_receiver *r, s7_bytes *block) {
    if (!r || !block) return S7_ERR_ARGUMENT;
    block->data = NULL;
    block->size = r->size;
    if (r->size) {
        block->data = malloc(r->size);
        if (!block->data) return S7_ERR_NO_MEMORY;
        memcpy(block->data, r->data, r->size);
    }
    r->size = 0;
    r->fragmented = false;
    r->total = 0;
    return S7_OK;
}
