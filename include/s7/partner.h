/* Partner (peer-to-peer) BSEND/USEND frames, as python-snap7's snap7.partner builds and reads them:
   USER_DATA PDUs of function group 6. Decoders are strict; payloads they return point into the input. */
#ifndef S7_PARTNER_H
#define S7_PARTNER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The largest block one BSEND transfers. */
#define S7_BSEND_MAX_BLOCK 65534u
/* USEND carries one to four data blocks. */
#define S7_USEND_MAX_ITEMS 4

/* One BSEND data unit. The first unit of a block has sequence 0 and carries the block length; the
   following ones carry the sequence number the receiver acknowledged the first with. */
typedef struct {
    uint16_t pdu_ref;
    uint8_t sequence;
    uint8_t du_ref;
    bool last;
    uint32_t r_id;
    bool has_block_length;
    uint16_t block_length;
    const uint8_t *payload;
    size_t payload_size;
} s7_bsend_unit;

typedef struct {
    uint16_t pdu_ref;
    uint8_t sequence;
    uint16_t error_code;
} s7_partner_ack;

typedef struct {
    uint16_t pdu_ref;
    uint32_t r_id;
    size_t count;
    const uint8_t *items[S7_USEND_MAX_ITEMS];
    size_t sizes[S7_USEND_MAX_ITEMS];
} s7_usend_frame;

s7_status s7_encode_bsend(const s7_bsend_unit *unit, s7_bytes *out);
s7_status s7_decode_bsend(const uint8_t *data, size_t size, s7_bsend_unit *unit);
s7_status s7_encode_partner_ack(const s7_partner_ack *ack, s7_bytes *out);
s7_status s7_decode_partner_ack(const uint8_t *data, size_t size, s7_partner_ack *ack);
s7_status s7_encode_usend(const s7_usend_frame *frame, s7_bytes *out);
s7_status s7_decode_usend(const uint8_t *data, size_t size, s7_usend_frame *frame);

/* How b_send splits a block for a negotiated PDU size: the payload bytes of the first data unit
   (pdu - 36) and of each following one (pdu - 34). The whole block goes in one unit when it fits. */
size_t s7_bsend_first_capacity(uint16_t pdu_size);
size_t s7_bsend_rest_capacity(uint16_t pdu_size);

/* The receiving side of BSEND (python-snap7's _b_recv_loop). */
typedef struct {
    bool fragmented;
    uint8_t *data;
    size_t size;
    size_t capacity;
    uint32_t total;
    uint64_t counter; /* the last sequence number handed out to a first data unit */
} s7_bsend_receiver;

typedef enum {
    S7_BSEND_INCOMPLETE, /* acknowledge and wait for the next data unit */
    S7_BSEND_BLOCK       /* a whole block arrived: s7_bsend_receiver_take() hands it over */
} s7_bsend_progress;

void s7_bsend_receiver_init(s7_bsend_receiver *r, uint64_t counter);
void s7_bsend_receiver_free(s7_bsend_receiver *r);
/* Feed one data unit. *ack_sequence gets the sequence number to acknowledge it with (also on errors
   past the decode). S7_ERR_PROTOCOL when the block is longer than announced or than 65534 bytes. */
s7_status s7_bsend_receiver_feed(s7_bsend_receiver *r, const s7_bsend_unit *unit, uint8_t *ack_sequence,
                                 s7_bsend_progress *progress);
/* After S7_BSEND_BLOCK: the block (the caller frees it); the receiver is ready for the next block. */
s7_status s7_bsend_receiver_take(s7_bsend_receiver *r, s7_bytes *block);

#ifdef __cplusplus
}
#endif

#endif
