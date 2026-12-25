#include "iso_io.h"
#include "thread.h"

#include <stdlib.h>

#include "buffer.h"

#define MAX_TSDU (1024u * 1024u)

s7_status s7_iso_send_tpdu(s7_socket s, const uint8_t *tpdu, size_t size, int timeout_ms) {
    s7_bytes frame;
    S7_TRY(s7_encode_tpkt(tpdu, size, &frame));
    s7_status st = s7_net_send_all(s, frame.data, frame.size, timeout_ms);
    s7_bytes_free(&frame);
    return st;
}

s7_status s7_iso_recv_tpdu(s7_socket s, s7_bytes *tpdu, int timeout_ms) {
    uint64_t started = s7_now_ms();
    uint8_t header[4];
    tpdu->data = NULL;
    tpdu->size = 0;
    S7_TRY(s7_net_recv_exact(s, header, 4, timeout_ms));
    size_t length;
    if (s7_tpkt_length(header, 4, &length) != S7_OK || length < 4) return S7_ERR_PROTOCOL;
    uint8_t *data = malloc(length - 4 ? length - 4 : 1);
    if (!data) return S7_ERR_NO_MEMORY;
    s7_status st = s7_net_recv_exact(s, data, length - 4, s7_ms_left(started, timeout_ms));
    if (st != S7_OK) {
        free(data);
        return st;
    }
    tpdu->data = data;
    tpdu->size = length - 4;
    return S7_OK;
}

s7_status s7_iso_send_pdu(s7_socket s, const uint8_t *pdu, size_t size, int timeout_ms) {
    s7_bytes dt;
    S7_TRY(s7_encode_cotp_dt(pdu, size, &dt));
    s7_status st = s7_iso_send_tpdu(s, dt.data, dt.size, timeout_ms);
    s7_bytes_free(&dt);
    return st;
}

s7_status s7_iso_send_pdus(s7_socket s, const s7_bytes *pdus, size_t count, int timeout_ms) {
    s7_buf frames;
    s7_buf_init(&frames);
    s7_status st = S7_OK;
    for (size_t i = 0; st == S7_OK && i < count; i++) {
        s7_bytes dt, frame;
        st = s7_encode_cotp_dt(pdus[i].data, pdus[i].size, &dt);
        if (st != S7_OK) break;
        st = s7_encode_tpkt(dt.data, dt.size, &frame);
        s7_bytes_free(&dt);
        if (st != S7_OK) break;
        s7_buf_append(&frames, frame.data, frame.size);
        s7_bytes_free(&frame);
        if (frames.failed) st = S7_ERR_NO_MEMORY;
    }
    if (st == S7_OK) st = s7_net_send_all(s, frames.data, frames.size, timeout_ms);
    s7_buf_free(&frames);
    return st;
}

s7_status s7_iso_recv_pdu(s7_socket s, s7_bytes *pdu, int timeout_ms) {
    uint64_t started = s7_now_ms();
    s7_buf joined;
    s7_buf_init(&joined);
    s7_status st;
    for (;;) {
        s7_bytes tpdu;
        st = s7_iso_recv_tpdu(s, &tpdu, s7_ms_left(started, timeout_ms));
        if (st != S7_OK) break;
        const uint8_t *data;
        size_t size;
        bool last;
        st = s7_decode_cotp_dt(tpdu.data, tpdu.size, &data, &size, &last);
        if (st == S7_OK) {
            s7_buf_append(&joined, data, size);
            if (joined.failed) st = S7_ERR_NO_MEMORY;
        }
        s7_bytes_free(&tpdu);
        if (st == S7_ERR_NO_MEMORY) break;
        if (st != S7_OK || joined.size > MAX_TSDU) {
            st = S7_ERR_PROTOCOL;
            break;
        }
        if (last) break;
    }
    if (st != S7_OK) {
        s7_buf_free(&joined);
        return st;
    }
    return s7_buf_take(&joined, pdu);
}
