#include "s7/ppi.h"

#include <string.h>

#include "buffer.h"

static uint8_t checksum(const uint8_t *body, size_t n) {
    unsigned sum = 0;
    for (size_t i = 0; i < n; i++) sum += body[i];
    return (uint8_t)sum;
}

/* body = DA SA FC payload, followed by FCS and 0x16. */
static s7_status finish(const uint8_t *body, size_t n, s7_ppi_frame_type type, s7_ppi_frame *f) {
    uint8_t k = body[n], e = body[n + 1];
    if (e != 0x16 || k != checksum(body, n) || n < 3) return S7_ERR_MALFORMED;
    f->type = type;
    f->destination = body[0];
    f->source = body[1];
    f->control = body[2];
    f->payload = body + 3;
    f->payload_size = n - 3;
    return S7_OK;
}

s7_status s7_ppi_decode_frame(const uint8_t *d, size_t n, s7_ppi_frame *f) {
    if (!f || (n && !d)) return S7_ERR_ARGUMENT;
    if (n == 0) return S7_ERR_TRUNCATED;
    switch (d[0]) {
    case 0xE5:
        if (n != 1) return S7_ERR_MALFORMED;
        memset(f, 0, sizeof *f);
        f->type = S7_PPI_SC;
        return S7_OK;
    case 0x10:
        if (n != 6) return S7_ERR_MALFORMED;
        return finish(d + 1, 3, S7_PPI_SD1, f);
    case 0x68:
        if (n < 4) return S7_ERR_MALFORMED;
        if (d[1] != d[2] || d[3] != 0x68) return S7_ERR_MALFORMED;
        if (n < 6 || n - 6 != d[1]) return S7_ERR_MALFORMED;
        return finish(d + 4, d[1], S7_PPI_SD2, f);
    case 0xA2:
        if (n != 14) return S7_ERR_MALFORMED;
        return finish(d + 1, 11, S7_PPI_SD3, f);
    default: return S7_ERR_MALFORMED;
    }
}

static s7_status encode(uint8_t start, uint8_t da, uint8_t sa, uint8_t fc, const uint8_t *p, size_t n, s7_bytes *out) {
    if (da > S7_PPI_MAX_STATION || sa > S7_PPI_MAX_STATION) return S7_ERR_RANGE;
    s7_buf b;
    s7_buf_init(&b);
    s7_buf_u8(&b, start);
    if (start == 0x68) {
        s7_buf_u8(&b, (uint8_t)(n + 3));
        s7_buf_u8(&b, (uint8_t)(n + 3));
        s7_buf_u8(&b, 0x68);
    }
    uint8_t head[3] = {da, sa, fc};
    s7_buf_append(&b, head, 3);
    s7_buf_append(&b, p, n);
    s7_buf_u8(&b, (uint8_t)(checksum(head, 3) + checksum(p, n)));
    s7_buf_u8(&b, 0x16);
    return s7_buf_take(&b, out);
}

s7_status s7_ppi_encode_sd1(uint8_t da, uint8_t sa, uint8_t fc, s7_bytes *out) {
    if (!out) return S7_ERR_ARGUMENT;
    return encode(0x10, da, sa, fc, NULL, 0, out);
}

s7_status s7_ppi_encode_sd2(uint8_t da, uint8_t sa, uint8_t fc, const uint8_t *p, size_t n, s7_bytes *out) {
    if (!out || (n && !p)) return S7_ERR_ARGUMENT;
    if (da > S7_PPI_MAX_STATION || sa > S7_PPI_MAX_STATION) return S7_ERR_RANGE;
    if (n + 3 > 249) return S7_ERR_RANGE;
    return encode(0x68, da, sa, fc, p, n, out);
}

s7_status s7_ppi_encode_sd3(uint8_t da, uint8_t sa, uint8_t fc, const uint8_t *p, size_t n, s7_bytes *out) {
    if (!out || (n && !p)) return S7_ERR_ARGUMENT;
    if (da > S7_PPI_MAX_STATION || sa > S7_PPI_MAX_STATION) return S7_ERR_RANGE;
    if (n != 8) return S7_ERR_RANGE;
    return encode(0xA2, da, sa, fc, p, n, out);
}

s7_status s7_ppi_read_frame(const s7_ppi_port *port, uint8_t raw[S7_PPI_MAX_FRAME], size_t *raw_size,
                            s7_ppi_frame *frame) {
    if (!port || !port->read || !raw || !raw_size || !frame) return S7_ERR_ARGUMENT;
    *raw_size = 0;
    S7_TRY(port->read(port->context, raw, 1));
    size_t head = 1, more;
    switch (raw[0]) {
    case 0xE5: *raw_size = 1; return s7_ppi_decode_frame(raw, 1, frame);
    case 0x10: more = 5; break;
    case 0xA2: more = 13; break;
    case 0x68:
        S7_TRY(port->read(port->context, raw + 1, 3));
        head = 4;
        if (raw[1] != raw[2] || raw[3] != 0x68) return S7_ERR_PROTOCOL;
        more = (size_t)raw[1] + 2;
        break;
    default: return S7_ERR_PROTOCOL;
    }
    S7_TRY(port->read(port->context, raw + head, more));
    *raw_size = head + more;
    return s7_ppi_decode_frame(raw, *raw_size, frame) == S7_OK ? S7_OK : S7_ERR_PROTOCOL;
}

static s7_status send_bytes(const s7_ppi_port *port, const s7_bytes *b) {
    return port->write ? port->write(port->context, b->data, b->size) : S7_ERR_ARGUMENT;
}

static s7_status poll(const s7_ppi_port *port, const s7_ppi_link *link, uint8_t control) {
    s7_bytes b;
    S7_TRY(s7_ppi_encode_sd1(link->station, link->local_station, control, &b));
    s7_status st = send_bytes(port, &b);
    s7_bytes_free(&b);
    return st;
}

s7_status s7_ppi_exchange(const s7_ppi_port *port, const s7_ppi_link *link, const uint8_t *pdu, size_t size,
                          s7_bytes *reply) {
    if (!port || !link || !reply || (size && !pdu)) return S7_ERR_ARGUMENT;
    reply->data = NULL;
    reply->size = 0;
    s7_bytes request;
    S7_TRY(s7_ppi_encode_sd2(link->station, link->local_station, 0x6C, pdu, size, &request));
    uint8_t raw[S7_PPI_MAX_FRAME];
    size_t raw_size;
    s7_ppi_frame f;
    s7_status st = S7_OK;
    for (unsigned attempt = 0; attempt < link->retries; attempt++) {
        st = send_bytes(port, &request);
        if (st != S7_OK) break;
        st = s7_ppi_read_frame(port, raw, &raw_size, &f);
        if (st == S7_OK) {
            if (f.type != S7_PPI_SC) st = S7_ERR_PROTOCOL;
            break;
        }
    }
    s7_bytes_free(&request);
    if (st != S7_OK) return st;
    uint8_t control = 0x5C;
    S7_TRY(poll(port, link, control));
    for (unsigned long reads = 0; reads < 2ul * link->retries; reads++) {
        st = s7_ppi_read_frame(port, raw, &raw_size, &f);
        if (st == S7_ERR_PROTOCOL) continue;
        if (st != S7_OK) return st;
        if (f.type == S7_PPI_SC) {
            control = control == 0x5C ? 0x7C : 0x5C;
            S7_TRY(poll(port, link, control));
            continue;
        }
        if (f.type == S7_PPI_SD2 && f.destination == link->local_station && f.source == link->station) {
            s7_buf b;
            s7_buf_init(&b);
            s7_buf_append(&b, f.payload, f.payload_size);
            return s7_buf_take(&b, reply);
        }
        return S7_ERR_PROTOCOL;
    }
    return S7_ERR_TIMEOUT;
}

typedef struct {
    uint8_t code;
    uint16_t db;
    uint8_t word_length;
} area_spec;

static area_spec spec_of(s7_ppi_area a) {
    switch (a) {
    case S7_PPI_AREA_V: return (area_spec){0x84, 1, 0x02};
    case S7_PPI_AREA_AI: return (area_spec){0x06, 0, 0x04};
    case S7_PPI_AREA_AQ: return (area_spec){0x07, 0, 0x04};
    case S7_PPI_AREA_C: return (area_spec){0x1E, 0, 0x1E};
    case S7_PPI_AREA_T: return (area_spec){0x1F, 0, 0x1F};
    case S7_PPI_AREA_S: return (area_spec){0x03, 0, 0x02};
    case S7_PPI_AREA_SM: return (area_spec){0x05, 0, 0x02};
    case S7_PPI_AREA_I: return (area_spec){0x81, 0, 0x02};
    case S7_PPI_AREA_Q: return (area_spec){0x82, 0, 0x02};
    default: return (area_spec){0x83, 0, 0x02};
    }
}

static bool element_addressed(uint8_t wl) { return wl == 0x1E || wl == 0x1F; }

size_t s7_ppi_item_size(s7_ppi_area area) { return spec_of(area).word_length == 0x02 ? 1 : 2; }

static bool start_fits(uint64_t start, uint64_t count, uint8_t wl, uint64_t item) {
    if (element_addressed(wl)) return start + count - 1 <= 0xFFFFFF;
    return start <= 0x1FFFFF && start + count * item - 1 <= 0x1FFFFF;
}

static void address_spec(s7_buf *b, area_spec s, uint32_t start, uint64_t count) {
    uint64_t address = element_addressed(s.word_length) ? start : (uint64_t)start * 8;
    s7_buf_u8(b, 0x0A);
    s7_buf_u8(b, 0x10);
    s7_buf_u8(b, s.word_length);
    s7_buf_u16(b, (uint16_t)count);
    s7_buf_u16(b, s.db);
    s7_buf_u8(b, s.code);
    s7_buf_u8(b, (uint8_t)(address >> 16));
    s7_buf_u8(b, (uint8_t)(address >> 8));
    s7_buf_u8(b, (uint8_t)address);
}

static bool valid_area(s7_ppi_area a) { return (unsigned)a <= (unsigned)S7_PPI_AREA_T; }

s7_status s7_ppi_read_request(uint16_t ref, s7_ppi_area area, uint32_t start, uint32_t count, uint32_t pdu,
                              s7_bytes *out) {
    if (!out || !valid_area(area)) return S7_ERR_ARGUMENT;
    area_spec s = spec_of(area);
    uint64_t item = s7_ppi_item_size(area);
    if (count < 1) return S7_ERR_RANGE;
    if ((uint64_t)count * item + 18 > pdu) return S7_ERR_RANGE;
    if (!start_fits(start, count, s.word_length, item)) return S7_ERR_RANGE;
    s7_buf b;
    s7_buf_init(&b);
    static const uint8_t head[] = {0x32, 0x01, 0x00, 0x00};
    s7_buf_append(&b, head, 4);
    s7_buf_u16(&b, ref);
    s7_buf_u16(&b, 14);
    s7_buf_u16(&b, 0);
    s7_buf_u8(&b, 0x04);
    s7_buf_u8(&b, 0x01);
    s7_buf_u8(&b, 0x12);
    address_spec(&b, s, start, count);
    return s7_buf_take(&b, out);
}

s7_status s7_ppi_write_request(uint16_t ref, s7_ppi_area area, uint32_t start, const uint8_t *data, size_t size,
                               uint32_t pdu, s7_bytes *out) {
    if (!out || !valid_area(area) || (size && !data)) return S7_ERR_ARGUMENT;
    area_spec s = spec_of(area);
    uint64_t item = s7_ppi_item_size(area);
    if (size == 0 || size % item != 0) return S7_ERR_RANGE;
    if ((uint64_t)size + 35 > pdu) return S7_ERR_RANGE;
    if (!start_fits(start, size / item, s.word_length, item)) return S7_ERR_RANGE;
    s7_buf b;
    s7_buf_init(&b);
    static const uint8_t head[] = {0x32, 0x01, 0x00, 0x00};
    s7_buf_append(&b, head, 4);
    s7_buf_u16(&b, ref);
    s7_buf_u16(&b, 14);
    s7_buf_u16(&b, (uint16_t)(4 + size));
    s7_buf_u8(&b, 0x05);
    s7_buf_u8(&b, 0x01);
    s7_buf_u8(&b, 0x12);
    address_spec(&b, s, start, size / item);
    s7_buf_u8(&b, 0x00);
    s7_buf_u8(&b, 0x04);
    s7_buf_u16(&b, (uint16_t)(size * 8));
    s7_buf_append(&b, data, size);
    return s7_buf_take(&b, out);
}
