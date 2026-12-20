/* Peer-to-peer partner connections (python-snap7's Partner): BSEND/BRECV blocks of up to 65534 bytes and
   USEND frames of one to four data blocks, over ISO-on-TCP. An active partner connects to a passive one;
   both can send and receive. The frames are the codecs of s7/partner.h. */
#ifndef S7_PARTNER_IO_H
#define S7_PARTNER_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/partner.h"
#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct s7_partner s7_partner;

typedef enum {
    S7_PARTNER_STOPPED = 0,   /* not started */
    S7_PARTNER_RUNNING = 1,   /* started; a passive partner waits for its peer */
    S7_PARTNER_CONNECTED = 2  /* connected to the peer */
} s7_partner_status;

typedef struct {
    uint16_t port;        /* TCP port: the passive partner listens on it, the active one connects to it (1102) */
    uint16_t local_tsap;  /* 0x0100 */
    uint16_t remote_tsap; /* 0x0102 */
    uint16_t pdu_length;  /* the PDU size to negotiate (480) */
    int timeout_ms;       /* connect, send and the frames after the first of a block (5000) */
} s7_partner_options;

void s7_partner_options_init(s7_partner_options *options);

/* What one receive got: a BSEND block (count 0, the block in items[0]) or a USEND frame (count 1-4). */
typedef struct {
    size_t count;
    uint32_t r_id;
    s7_bytes items[S7_USEND_MAX_ITEMS];
} s7_partner_data;

void s7_partner_data_free(s7_partner_data *data);

/* A stopped partner; NULL when out of memory. */
s7_partner *s7_partner_new(bool active, const s7_partner_options *options);
/* Stop the partner and release it. Safe on NULL. */
void s7_partner_free(s7_partner *partner);

/* Start: an active partner connects to remote_ip (COTP, then setup communication) before this returns; a
   passive one listens on local_ip (NULL: all addresses) and accepts its peer on a background thread.
   S7_ERR_BUSY when it already runs. */
s7_status s7_partner_start(s7_partner *partner, const char *local_ip, const char *remote_ip);
/* Wait up to timeout_ms for the connection: S7_ERR_TIMEOUT when the peer has not connected. */
s7_status s7_partner_wait_connected(s7_partner *partner, int timeout_ms);
/* Close the connection and stop listening; waits for pending asynchronous operations. */
void s7_partner_stop(s7_partner *partner);
s7_partner_status s7_partner_get_status(s7_partner *partner);
/* The port a started passive partner listens on (useful with port 0); 0 otherwise. */
uint16_t s7_partner_listen_port(s7_partner *partner);
/* The PDU size negotiated with the peer (the requested one before). */
uint16_t s7_partner_pdu_length(s7_partner *partner);

/* Send a block (at most 65534 bytes) with r_id and wait for the peer to acknowledge every data unit. */
s7_status s7_partner_b_send(s7_partner *partner, uint32_t r_id, const uint8_t *data, size_t size);
/* Send a USEND frame of `count` (1-4) blocks; it must fit one PDU (pdu - 28 bytes, odd blocks padded). */
s7_status s7_partner_u_send(s7_partner *partner, uint32_t r_id, const uint8_t *const *items, const size_t *sizes,
                            size_t count);
/* Receive one block or USEND frame within timeout_ms (S7_ERR_TIMEOUT when nothing came). */
s7_status s7_partner_b_recv(s7_partner *partner, int timeout_ms, s7_partner_data *data);

/* Asynchronous BSEND: copies the block and sends it on a background thread. S7_ERR_BUSY while one runs. */
s7_status s7_partner_as_b_send(s7_partner *partner, uint32_t r_id, const uint8_t *data, size_t size);
/* S7_ERR_BUSY while the send runs, then its result. */
s7_status s7_partner_check_as_b_send(s7_partner *partner);
/* Wait up to timeout_ms (negative: forever) for the send; S7_ERR_TIMEOUT when it still runs. */
s7_status s7_partner_wait_as_b_send(s7_partner *partner, int timeout_ms);

/* Asynchronous receive on a background thread until a block or frame arrives or the partner stops. */
s7_status s7_partner_as_b_recv(s7_partner *partner);
/* S7_ERR_BUSY while waiting; then its result and, on S7_OK, what arrived (the caller frees it). */
s7_status s7_partner_check_as_b_recv(s7_partner *partner, s7_partner_data *data);
s7_status s7_partner_wait_as_b_recv(s7_partner *partner, int timeout_ms, s7_partner_data *data);

/* Callbacks run on the asynchronous threads: after each received block or frame (the data is only valid
   during the call) and after each asynchronous send. */
typedef void (*s7_partner_recv_callback)(void *context, const s7_partner_data *data);
typedef void (*s7_partner_send_callback)(void *context, s7_status result);
void s7_partner_set_recv_callback(s7_partner *partner, s7_partner_recv_callback callback, void *context);
void s7_partner_set_send_callback(s7_partner *partner, s7_partner_send_callback callback, void *context);

typedef struct {
    uint64_t bytes_sent, bytes_received;
    uint32_t send_errors, receive_errors;
    uint32_t last_send_ms, last_receive_ms;
} s7_partner_stats;
void s7_partner_get_stats(s7_partner *partner, s7_partner_stats *stats);

#ifdef __cplusplus
}
#endif

#endif
