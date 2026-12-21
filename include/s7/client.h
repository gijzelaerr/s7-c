/* The classic S7 client: python-snap7's Client over ISO-on-TCP (RFC 1006), blocking, one request at a time.
 *
 * Every function returns S7_OK or an error status. When the PLC refuses a request, the status is S7_ERR_PLC and
 * s7_client_last_plc_error() gives the code it answered with. A client is not thread safe: use one per thread or
 * serialize the calls. */
#ifndef S7_CLIENT_H
#define S7_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/iso.h"
#include "s7/protocol.h"
#include "s7/status.h"
#include "s7/szl.h"
#include "s7/tags.h"
#include "s7/values.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Connection types of the remote TSAP (python-snap7's set_connection_type). */
#define S7_CONNECTION_PG 1u
#define S7_CONNECTION_OP 2u
#define S7_CONNECTION_BASIC 3u

typedef struct s7_connect_options {
    const char *host;         /**< IPv4 or IPv6 address or host name */
    uint16_t port;            /**< 102 */
    unsigned rack;            /**< 0 */
    unsigned slot;            /**< 2 for S7-300/400 (the default), 1 for S7-1200/1500 */
    unsigned connection_type; /**< S7_CONNECTION_PG */
    uint16_t local_tsap;      /**< 0x0100 */
    uint16_t remote_tsap;     /**< 0: connection_type << 8 | rack << 5 | slot */
    uint16_t pdu_request;     /**< the PDU length to ask for: 480 */
    int timeout_ms;           /**< connect and per-request timeout: 5000 */
    /** Connect through the CPU at host, rack and slot to this target on another S7 subnet (NULL: direct). */
    const s7_routing_target *route;
} s7_connect_options;

/** Fill in the defaults. */
void s7_connect_options_init(s7_connect_options *options);

typedef struct s7_client s7_client;

s7_client *s7_client_new(void);
/** Disconnect and release the client. Safe on NULL. */
void s7_client_free(s7_client *client);

s7_status s7_client_connect(s7_client *client, const s7_connect_options *options);
void s7_client_disconnect(s7_client *client);
bool s7_client_connected(const s7_client *client);
/** The PDU length negotiated at connect. */
uint16_t s7_client_pdu_length(const s7_client *client);
/** The code of the PLC's last refusal: an S7 error class and code (class << 8 | code), a USER_DATA error, or an
 * item return code. */
uint16_t s7_client_last_plc_error(const s7_client *client);
/** Change the per-request timeout. */
void s7_client_set_timeout(s7_client *client, int timeout_ms);

/* --- memory ---------------------------------------------------------------------------------------------- */

/** Read `count` elements of `word_length` (0: the area's default, s7_area_word_length()) into `out`, which holds
 * exactly count * s7_word_length_size() bytes. Long reads are split to fit the PDU. A BIT element is one byte
 * holding 0 or 1, read one per request. */
s7_status s7_client_read_area(s7_client *client, s7_area area, uint16_t db_number, uint32_t start,
                              s7_word_length word_length, uint32_t count, uint8_t *out, size_t out_size);
/** Write `size` bytes (whole elements of `word_length`, 0: the area's default). Long writes are split. */
s7_status s7_client_write_area(s7_client *client, s7_area area, uint16_t db_number, uint32_t start,
                               s7_word_length word_length, const uint8_t *data, size_t size);

s7_status s7_client_db_read(s7_client *client, uint16_t db_number, uint32_t start, uint8_t *out, size_t size);
s7_status s7_client_db_write(s7_client *client, uint16_t db_number, uint32_t start, const uint8_t *data, size_t size);
s7_status s7_client_eb_read(s7_client *client, uint32_t start, uint8_t *out, size_t size); /**< inputs */
s7_status s7_client_eb_write(s7_client *client, uint32_t start, const uint8_t *data, size_t size);
s7_status s7_client_ab_read(s7_client *client, uint32_t start, uint8_t *out, size_t size); /**< outputs */
s7_status s7_client_ab_write(s7_client *client, uint32_t start, const uint8_t *data, size_t size);
s7_status s7_client_mb_read(s7_client *client, uint32_t start, uint8_t *out, size_t size); /**< markers */
s7_status s7_client_mb_write(s7_client *client, uint32_t start, const uint8_t *data, size_t size);
/** Timers and counters: `count` 2-byte elements from element `start`. */
s7_status s7_client_tm_read(s7_client *client, uint32_t start, uint32_t count, uint8_t *out);
s7_status s7_client_tm_write(s7_client *client, uint32_t start, uint32_t count, const uint8_t *data);
s7_status s7_client_ct_read(s7_client *client, uint32_t start, uint32_t count, uint8_t *out);
s7_status s7_client_ct_write(s7_client *client, uint32_t start, uint32_t count, const uint8_t *data);

/** The whole DB: its size from the block info (MC7 size, or 65536 when that is 0) unless `size` is given. */
s7_status s7_client_db_get(s7_client *client, uint16_t db_number, size_t size, s7_bytes *out);
/** Fill the DB (or its first `size` bytes) with `filler`. */
s7_status s7_client_db_fill(s7_client *client, uint16_t db_number, uint8_t filler, size_t size);

/** One item of s7_client_read_multi(): `size` bytes (counters and timers: elements) read into `data`, which holds
 * size bytes (twice that for counters and timers). */
typedef struct s7_multi_item {
    s7_area area;
    uint16_t db_number;
    uint32_t start;
    uint32_t size;
    uint8_t *data;
} s7_multi_item;
/** Read the items in as few requests as possible: byte areas go through the read optimizer, counters and timers
 * are read one by one (python-snap7's read_multi_vars). Every item is checked before the first request. */
s7_status s7_client_read_multi(s7_client *client, s7_multi_item *items, size_t count);
/** Write the items one after the other (`data` holds `size` bytes; counters and timers: 2 * size). */
s7_status s7_client_write_multi(s7_client *client, const s7_multi_item *items, size_t count);

/* --- tags ------------------------------------------------------------------------------------------------ */

/** Read a tag's values; release them with s7_values_free(). */
s7_status s7_client_read_tag(s7_client *client, const s7_tag *tag, s7_value **values, size_t *count);
/** Write a tag's values (a BOOL keeps the other bits of its byte, read first). */
s7_status s7_client_write_tag(s7_client *client, const s7_tag *tag, const s7_value *values, size_t count);

/* --- information ------------------------------------------------------------------------------------------ */

/** The SZL payload python-snap7's read_szl returns (LENTHDR, N_DR and the records), all fragments joined. */
s7_status s7_client_read_szl(s7_client *client, uint16_t id, uint16_t index, s7_bytes *payload);
/** The SZL IDs the CPU offers (SZL 0x0000); release *ids with free(). */
s7_status s7_client_read_szl_list(s7_client *client, uint16_t **ids, size_t *count);
s7_status s7_client_get_cpu_info(s7_client *client, s7_cpu_info *info);
s7_status s7_client_get_cpu_state(s7_client *client, s7_cpu_status *state);
s7_status s7_client_get_cp_info(s7_client *client, s7_cp_info *info);
s7_status s7_client_get_order_code(s7_client *client, s7_order_code *code);
s7_status s7_client_get_protection(s7_client *client, s7_protection *protection);
/** The diagnostic buffer records in the order the CPU sends them; release *entries with free(). */
s7_status s7_client_read_diagnostic_buffer(s7_client *client, s7_diag_entry **entries, size_t *count);
s7_status s7_client_get_plc_datetime(s7_client *client, s7_datetime *value);
s7_status s7_client_set_plc_datetime(s7_client *client, const s7_datetime *value);
/** Set the PLC clock to this computer's local time. */
s7_status s7_client_set_plc_system_datetime(s7_client *client);

/* --- blocks ----------------------------------------------------------------------------------------------- */

s7_status s7_client_list_blocks(s7_client *client, s7_block_counts *counts);
/** The blocks of one type; release *entries with free(). */
s7_status s7_client_list_blocks_of_type(s7_client *client, s7_block_type type, s7_block_entry **entries,
                                        size_t *count);
s7_status s7_client_get_block_info(s7_client *client, s7_block_type type, uint16_t number, s7_block_info *info);
/** The whole block as the PLC stores it (the 36-byte compact header, the MC7 code and the rest). */
s7_status s7_client_full_upload(s7_client *client, s7_block_type type, uint16_t number, s7_bytes *block);
/** The block's MC7 code only. */
s7_status s7_client_upload(s7_client *client, s7_block_type type, uint16_t number, s7_bytes *code);
/** Download a block as s7_client_full_upload() returns it (python-snap7's download: the PLC asks for the
 * fragments; the block is not inserted afterwards). */
s7_status s7_client_download(s7_client *client, s7_block_type type, uint16_t number, const uint8_t *block,
                             size_t size);
s7_status s7_client_delete(s7_client *client, s7_block_type type, uint16_t number);

/* --- control ---------------------------------------------------------------------------------------------- */

s7_status s7_client_plc_stop(s7_client *client);
s7_status s7_client_plc_hot_start(s7_client *client);
s7_status s7_client_plc_cold_start(s7_client *client);
s7_status s7_client_compress(s7_client *client);
s7_status s7_client_copy_ram_to_rom(s7_client *client);
/** Legitimate the session with a password of 1 to 8 characters. */
s7_status s7_client_set_session_password(s7_client *client, const char *password);
s7_status s7_client_clear_session_password(s7_client *client);

/** Send a raw S7 PDU and return the PDU that answers it (python-snap7's iso_exchange_buffer). */
s7_status s7_client_exchange(s7_client *client, const uint8_t *pdu, size_t size, s7_bytes *reply);

#ifdef __cplusplus
}
#endif

#endif
