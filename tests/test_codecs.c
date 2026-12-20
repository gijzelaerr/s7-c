/* Unit tests: the request encoders against the server core, and round trips of the frame codecs. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/discovery.h"
#include "s7/logo.h"
#include "s7/partner.h"
#include "s7/ppi.h"
#include "s7/protocol.h"
#include "s7/server.h"

static int failures;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static const s7_server_clock clock_now = {2026, 12, 20, 10, 30, 15, 250, 1};

/* Serve one PDU and decode the one reply. */
static s7_status serve(s7_server_core *core, s7_server_session *session, const s7_bytes *request, s7_bytes *reply,
                       s7_response *response) {
    s7_bytes frames[2];
    size_t count;
    s7_status st = s7_server_serve(core, session, &clock_now, request->data, request->size, frames, &count);
    if (st != S7_OK) return st;
    if (count != 1) return S7_ERR_PROTOCOL;
    *reply = frames[0];
    return s7_decode_response(reply->data, reply->size, response);
}

static void test_server_read_write(void) {
    s7_server_core core;
    s7_server_core_init(&core, S7_SERVER_CPU_RUN);
    uint8_t db[16] = {0};
    CHECK(s7_server_core_register(&core, S7_AREA_DB, 1, db, sizeof db, false) == S7_OK);
    s7_server_session *session = s7_server_session_new();

    s7_setup setup = {1, 1, 960};
    s7_bytes request, reply;
    s7_response response;
    CHECK(s7_encode_setup_communication(1, &setup, &request) == S7_OK);
    CHECK(serve(&core, session, &request, &reply, &response) == S7_OK);
    s7_setup negotiated;
    CHECK(s7_decode_setup_communication(&response, 1, &negotiated) == S7_OK);
    CHECK(negotiated.pdu_length == 480);
    s7_bytes_free(&request);
    s7_bytes_free(&reply);

    s7_range range = {S7_AREA_DB, 1, 4, 4};
    const uint8_t payload[4] = {1, 2, 3, 4};
    CHECK(s7_encode_write(2, &range, payload, 4, &request) == S7_OK);
    CHECK(serve(&core, session, &request, &reply, &response) == S7_OK);
    uint8_t code = 0;
    CHECK(s7_decode_write(&response, 2, &code) == S7_OK);
    s7_bytes_free(&request);
    s7_bytes_free(&reply);

    CHECK(s7_encode_read(3, &range, &request) == S7_OK);
    CHECK(serve(&core, session, &request, &reply, &response) == S7_OK);
    const uint8_t *read = NULL;
    CHECK(s7_decode_read(&response, 3, S7_AREA_DB, 4, &read) == S7_OK);
    CHECK(read && memcmp(read, payload, 4) == 0);
    s7_bytes_free(&request);
    s7_bytes_free(&reply);

    /* Past the end of the DB: the item fails with 0x05. */
    s7_range beyond = {S7_AREA_DB, 1, 14, 4};
    CHECK(s7_encode_read(4, &beyond, &request) == S7_OK);
    CHECK(serve(&core, session, &request, &reply, &response) == S7_OK);
    CHECK(s7_decode_read(&response, 4, S7_AREA_DB, 4, &read) != S7_OK);
    s7_bytes_free(&request);
    s7_bytes_free(&reply);

    CHECK(s7_server_core_area(&core, S7_AREA_DB, 1)->data[5] == 2);
    s7_server_session_free(session);
    s7_server_core_free(&core);
}

static void test_server_session_stream(void) {
    s7_server_core core;
    s7_server_core_init(&core, S7_SERVER_CPU_STOP);
    s7_server_session *session = s7_server_session_new();
    /* A connection request with calling and called TSAPs, split over two feeds. */
    const uint8_t cr[] = {0x03, 0x00, 0x00, 0x16, 0x11, 0xE0, 0x00, 0x00, 0x00, 0x01, 0x00, 0xC0,
                          0x01, 0x0A, 0xC1, 0x02, 0x01, 0x00, 0xC2, 0x02, 0x01, 0x02};
    s7_bytes out;
    bool closed;
    CHECK(s7_server_session_feed(&core, session, &clock_now, cr, 10, &out, &closed) == S7_OK);
    CHECK(out.size == 0 && !closed);
    s7_bytes_free(&out);
    CHECK(s7_server_session_feed(&core, session, &clock_now, cr + 10, sizeof cr - 10, &out, &closed) == S7_OK);
    CHECK(!closed && out.size == 22 && out.data[5] == 0xD0);
    s7_bytes_free(&out);
    /* A disconnect request is confirmed and ends the connection. */
    const uint8_t dr[] = {0x03, 0x00, 0x00, 0x0B, 0x06, 0x80, 0x00, 0x00, 0x01, 0x00, 0x01};
    CHECK(s7_server_session_feed(&core, session, &clock_now, dr, sizeof dr, &out, &closed) == S7_OK);
    CHECK(closed && out.size == 10 && out.data[5] == 0xC0);
    s7_bytes_free(&out);
    s7_server_session_free(session);
    s7_server_core_free(&core);
}

static void test_partner(void) {
    const uint8_t payload[3] = {9, 8, 7};
    s7_bsend_unit u = {0x1234, 0, 5, true, 0xA0B0C0D0u, true, 3, payload, 3};
    s7_bytes frame;
    CHECK(s7_encode_bsend(&u, &frame) == S7_OK);
    s7_bsend_unit back;
    CHECK(s7_decode_bsend(frame.data, frame.size, &back) == S7_OK);
    CHECK(back.pdu_ref == 0x1234 && back.du_ref == 5 && back.last && back.r_id == 0xA0B0C0D0u);
    CHECK(back.has_block_length && back.block_length == 3 && back.payload_size == 3);
    s7_bsend_receiver r;
    s7_bsend_receiver_init(&r, 255);
    uint8_t seq;
    s7_bsend_progress progress;
    CHECK(s7_bsend_receiver_feed(&r, &back, &seq, &progress) == S7_OK);
    CHECK(seq == 1 && progress == S7_BSEND_BLOCK);
    s7_bytes block;
    CHECK(s7_bsend_receiver_take(&r, &block) == S7_OK);
    CHECK(block.size == 3 && memcmp(block.data, payload, 3) == 0);
    s7_bytes_free(&block);
    s7_bsend_receiver_free(&r);
    s7_bytes_free(&frame);

    s7_partner_ack ack = {7, 1, 0}, ack_back;
    CHECK(s7_encode_partner_ack(&ack, &frame) == S7_OK);
    CHECK(s7_decode_partner_ack(frame.data, frame.size, &ack_back) == S7_OK);
    CHECK(ack_back.pdu_ref == 7 && ack_back.sequence == 1 && ack_back.error_code == 0);
    s7_bytes_free(&frame);

    s7_usend_frame f = {0, 42, 2, {payload, payload}, {3, 2}}, f_back;
    CHECK(s7_encode_usend(&f, &frame) == S7_OK);
    CHECK(s7_decode_usend(frame.data, frame.size, &f_back) == S7_OK);
    CHECK(f_back.count == 2 && f_back.sizes[0] == 3 && f_back.sizes[1] == 2 && f_back.r_id == 42);
    s7_bytes_free(&frame);
}

static void test_ppi(void) {
    const uint8_t pdu[4] = {0x32, 0x01, 0x00, 0x00};
    s7_bytes frame;
    CHECK(s7_ppi_encode_sd2(2, 0, 0x6C, pdu, 4, &frame) == S7_OK);
    s7_ppi_frame f;
    CHECK(s7_ppi_decode_frame(frame.data, frame.size, &f) == S7_OK);
    CHECK(f.type == S7_PPI_SD2 && f.destination == 2 && f.control == 0x6C && f.payload_size == 4);
    frame.data[frame.size - 2] ^= 1; /* checksum */
    CHECK(s7_ppi_decode_frame(frame.data, frame.size, &f) != S7_OK);
    s7_bytes_free(&frame);
    CHECK(s7_ppi_encode_sd1(127, 0, 0x5C, &frame) == S7_ERR_RANGE);
    CHECK(s7_ppi_read_request(1, S7_PPI_AREA_V, 100, 4, 240, &frame) == S7_OK);
    CHECK(frame.size == 24 && frame.data[20] == 0x84);
    s7_bytes_free(&frame);
}

static void test_logo(void) {
    s7_logo_address a;
    CHECK(s7_logo_parse("V10.3", 5, &a) == S7_OK && a.kind == S7_LOGO_BIT && a.start == 83);
    char text[16];
    size_t n;
    CHECK(s7_logo_render(&a, text, sizeof text, &n) == S7_OK && n == 5 && memcmp(text, "V10.3", 5) == 0);
    CHECK(s7_logo_parse("VW20", 4, &a) == S7_OK && a.kind == S7_LOGO_WORD && a.start == 20);
    uint8_t out[4];
    size_t size;
    CHECK(s7_logo_encode(&a, -2, 0, out, &size) == S7_OK && size == 2 && out[0] == 0xFF && out[1] == 0xFE);
    int32_t value;
    CHECK(s7_logo_decode(&a, out, 2, &value) == S7_OK && value == -2);
    CHECK(s7_logo_parse("M10", 3, &a) != S7_OK);
}

static void test_discovery(void) {
    const uint8_t src[6] = {2, 0, 0, 0, 0, 1};
    s7_bytes frame;
    CHECK(s7_dcp_identify_request(s7_dcp_identify_multicast, src, 7, &frame) == S7_OK);
    CHECK(frame.size == 30 && frame.data[12] == 0x88 && frame.data[13] == 0x92);
    s7_bytes_free(&frame);
}

int main(void) {
    test_server_read_write();
    test_server_session_stream();
    test_partner();
    test_ppi();
    test_logo();
    test_discovery();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    puts("all codec tests pass");
    return 0;
}
