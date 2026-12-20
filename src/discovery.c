#include "s7/discovery.h"

#include <string.h>

#include "buffer.h"
#include "s7/db.h"

const uint8_t s7_dcp_identify_multicast[6] = {0x01, 0x0E, 0xCF, 0x00, 0x00, 0x00};

s7_status s7_dcp_identify_request(const uint8_t dst[6], const uint8_t src[6], uint32_t xid, s7_bytes *out) {
    if (!dst || !src || !out) return S7_ERR_ARGUMENT;
    s7_buf b;
    s7_buf_init(&b);
    s7_buf_append(&b, dst, 6);
    s7_buf_append(&b, src, 6);
    s7_buf_u16(&b, S7_DCP_ETHERTYPE);
    s7_buf_u16(&b, 0xFEFE);
    s7_buf_u8(&b, 0x05);
    s7_buf_u8(&b, 0x00);
    s7_buf_u32(&b, xid);
    s7_buf_u16(&b, 0x80);
    s7_buf_u16(&b, 4);
    s7_buf_u8(&b, 0xFF);
    s7_buf_u8(&b, 0xFF);
    s7_buf_u16(&b, 0);
    return s7_buf_take(&b, out);
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)((unsigned)p[0] << 8 | p[1]); }

/* The value after the two BlockInfo bytes, without trailing zeros; it must be UTF-8. */
static s7_status text_value(const uint8_t *v, size_t n, const uint8_t **out, size_t *out_size) {
    v += 2;
    n -= 2;
    while (n > 0 && v[n - 1] == 0) n--;
    if (!s7_utf8_valid(v, n)) return S7_ERR_MALFORMED;
    *out = v;
    *out_size = n;
    return S7_OK;
}

s7_status s7_dcp_parse_response(const uint8_t mac[6], uint32_t xid, const uint8_t *d, size_t n, s7_dcp_device *dev,
                                bool *mine) {
    if (!mac || !dev || !mine || (n && !d)) return S7_ERR_ARGUMENT;
    *mine = false;
    if (n < 26) return S7_ERR_MALFORMED;
    if (d[12] != 0x88 || d[13] != 0x92) return S7_ERR_MALFORMED;
    size_t data_length = be16(d + 24);
    if (n - 26 < data_length) return S7_ERR_MALFORMED;
    const uint8_t *blocks = d + 26;
    /* Every block must be whole, with a zero fill byte after an odd value, and fill the data exactly. */
    for (size_t at = 0; at < data_length;) {
        if (data_length - at < 4) return S7_ERR_MALFORMED;
        size_t len = be16(blocks + at + 2);
        at += 4;
        if (data_length - at < len) return S7_ERR_MALFORMED;
        at += len;
        if (len % 2) {
            if (at >= data_length || blocks[at] != 0) return S7_ERR_MALFORMED;
            at++;
        }
        if (len < 2) return S7_ERR_MALFORMED; /* an Identify response block starts with BlockInfo */
    }
    uint32_t frame_xid = (uint32_t)be16(d + 18) << 16 | be16(d + 20);
    if (be16(d + 14) != 0xFEFF || d[16] != 0x05 || d[17] != 0x01 || be16(d + 22) != 0) return S7_ERR_MALFORMED;
    if (memcmp(d, mac, 6) != 0 || frame_xid != xid) return S7_OK;
    memset(dev, 0, sizeof *dev);
    memcpy(dev->mac, d + 6, 6);
    for (size_t at = 0; at < data_length;) {
        uint8_t opt = blocks[at], sub = blocks[at + 1];
        size_t len = be16(blocks + at + 2);
        const uint8_t *v = blocks + at + 4;
        at += 4 + len + len % 2;
        if (opt == 2 && sub == 2) {
            S7_TRY(text_value(v, len, &dev->name, &dev->name_size));
        } else if (opt == 1 && sub == 2) {
            if (len != 14) return S7_ERR_MALFORMED;
            dev->has_ip = true;
            memcpy(dev->ip, v + 2, 4);
            memcpy(dev->netmask, v + 6, 4);
            memcpy(dev->gateway, v + 10, 4);
        } else if (opt == 2 && sub == 1) {
            S7_TRY(text_value(v, len, &dev->family, &dev->family_size));
        }
    }
    *mine = true;
    return S7_OK;
}
