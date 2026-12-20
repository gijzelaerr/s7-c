/**
 * @file
 * ISO on TCP without I/O: RFC 1006 TPKT frames and the ISO 8073 class 0 COTP TPDUs a client
 * and the server emulator exchange (connection request and confirm, data), with S7 routing in
 * the connection request (libnodave's 28-byte TSAPs, as python-snap7 sends them).
 */
#ifndef S7_ISO_H
#define S7_ISO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** COTP TPDU codes. */
enum {
    S7_COTP_CR = 0xe0,
    S7_COTP_CC = 0xd0,
    S7_COTP_DR = 0x80,
    S7_COTP_DC = 0xc0,
    S7_COTP_DT = 0xf0
};

/** The TPDU size exponents python-snap7 offers (2^7 = 128 to 2^13 = 8192 bytes). */
typedef enum s7_tpdu_size {
    S7_TPDU_128 = 0x07,
    S7_TPDU_256 = 0x08,
    S7_TPDU_512 = 0x09,
    S7_TPDU_1024 = 0x0a,
    S7_TPDU_2048 = 0x0b,
    S7_TPDU_4096 = 0x0c,
    S7_TPDU_8192 = 0x0d
} s7_tpdu_size;

/** A TPKT frame around `payload`: 7 to 65535 bytes in all. */
s7_status s7_encode_tpkt(const uint8_t *payload, size_t size, s7_bytes *out);
/** The length of the TPKT frame that starts `data` (at least 4 bytes): S7_ERR_PROTOCOL for a
 * version other than 3 or a length below 7. */
s7_status s7_tpkt_length(const uint8_t *data, size_t size, size_t *length);

/** The S7 routing target of a routed connection request. */
typedef struct s7_routing_target {
    uint16_t subnet_first;  /**< S7 subnet ID, first part (`0152` of `0152-0013`) */
    uint16_t subnet_second; /**< second part */
    uint8_t address[16];    /**< MPI/PROFIBUS address (1 byte) or IPv4 address (4 bytes) */
    size_t address_length;  /**< 1 to 16 */
    uint16_t tsap;          /**< the target's TSAP: connection type << 8 | rack << 5 | slot */
} s7_routing_target;

/** A connection request (COTP CR, without TPKT). `remote_tsap` is the called TSAP's bytes (two for
 * a rack/slot TSAP); with `routing`, the TSAPs are the 28-byte routed ones and `remote_tsap` is
 * ignored. */
s7_status s7_encode_cotp_cr(uint16_t source_reference, uint16_t local_tsap, const uint8_t *remote_tsap,
                            size_t remote_tsap_size, uint8_t tpdu_size, const s7_routing_target *routing,
                            s7_bytes *out);
/** Check a connection confirm (COTP CC): the peer's reference and, when the CC carries a valid
 * TPDU size, that size (else `*tpdu_size` is left as it is). */
s7_status s7_decode_cotp_cc(const uint8_t *tpdu, size_t size, uint16_t *peer_reference, size_t *tpdu_size);
/** The 28-byte calling TSAP of a routed connection request. */
void s7_encode_routed_calling_tsap(uint16_t local_tsap, uint8_t out[28]);
/** The 28-byte called TSAP of a routed connection request. */
s7_status s7_encode_routed_called_tsap(const s7_routing_target *target, uint8_t out[28]);
/** Decode a routed called TSAP (exactly 28 bytes, the address padded with zeros). */
s7_status s7_decode_routed_called_tsap(const uint8_t *data, size_t size, s7_routing_target *target);
/** Parse an S7 subnet ID as STEP 7 shows it, `0152-0013`. */
s7_status s7_parse_subnet_id(const char *text, uint16_t *first, uint16_t *second);
/** The TSAP of a rack and slot: connection type << 8 | rack << 5 | slot. */
uint16_t s7_rack_slot_tsap(unsigned connection_type, unsigned rack, unsigned slot);

/** A COTP data TPDU (`02 f0 80`, end of TSDU) carrying `size` bytes. */
s7_status s7_encode_cotp_dt(const uint8_t *data, size_t size, s7_bytes *out);
/** The payload of a COTP data TPDU (python-snap7's _parse_cotp_data): header length 2, type DT,
 * TPDU number 0; `last` reports the end-of-TSDU bit. */
s7_status s7_decode_cotp_dt(const uint8_t *tpdu, size_t size, const uint8_t **data, size_t *data_size, bool *last);

#ifdef __cplusplus
}
#endif

#endif
