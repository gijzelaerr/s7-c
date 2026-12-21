/**
 * @file
 * Classic S7 PDU codecs without I/O: the requests a client sends and the checks of the
 * replies it gets, as python-snap7 and the s7-lean model lay them out.
 *
 * PDUs here are unframed S7 PDUs (they start with 0x32), without TPKT and COTP. Every
 * encoder returns S7_OK and the PDU in `out` (free it with s7_bytes_free()), or an error
 * and an empty `out`. Every decoder reads only inside its input, accepts only the exact
 * layout and returns views into that input; S7_ERR_PLC means the reply is well formed
 * but the PLC reports a failure.
 */
#ifndef S7_PROTOCOL_H
#define S7_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** PDU types (byte 1 of an S7 PDU). */
enum {
    S7_PDU_JOB = 0x01,
    S7_PDU_ACK = 0x02,
    S7_PDU_ACK_DATA = 0x03,
    S7_PDU_USERDATA = 0x07
};

/** Job functions (the first parameter byte). */
enum {
    S7_FUNC_READ = 0x04,
    S7_FUNC_WRITE = 0x05,
    S7_FUNC_REQUEST_DOWNLOAD = 0x1a,
    S7_FUNC_DOWNLOAD = 0x1b,
    S7_FUNC_DOWNLOAD_ENDED = 0x1c,
    S7_FUNC_START_UPLOAD = 0x1d,
    S7_FUNC_UPLOAD = 0x1e,
    S7_FUNC_END_UPLOAD = 0x1f,
    S7_FUNC_PLC_CONTROL = 0x28,
    S7_FUNC_PLC_STOP = 0x29,
    S7_FUNC_SETUP_COMMUNICATION = 0xf0
};

/** USER_DATA function groups and subfunctions. */
enum {
    S7_GROUP_BLOCKS = 0x03,
    S7_GROUP_SZL = 0x04,
    S7_GROUP_SECURITY = 0x05,
    S7_GROUP_CLOCK = 0x07,
    S7_SUB_LIST_BLOCKS = 0x01,
    S7_SUB_LIST_BLOCKS_OF_TYPE = 0x02,
    S7_SUB_BLOCK_INFO = 0x03,
    S7_SUB_READ_SZL = 0x01,
    S7_SUB_READ_CLOCK = 0x01,
    S7_SUB_SET_CLOCK = 0x02,
    S7_SUB_SET_PASSWORD = 0x01,
    S7_SUB_CLEAR_PASSWORD = 0x02
};

/** Transport sizes of a data item. */
enum {
    S7_TS_BIT = 0x03,
    S7_TS_BYTE = 0x04,
    S7_TS_INT = 0x05,
    S7_TS_REAL = 0x07,
    S7_TS_OCTET = 0x09
};

/** Memory areas, by their S7 area code (python-snap7's Area). */
typedef enum s7_area {
    S7_AREA_PE = 0x81, /**< process inputs (I, E) */
    S7_AREA_PA = 0x82, /**< process outputs (Q, A) */
    S7_AREA_MK = 0x83, /**< markers (M) */
    S7_AREA_DB = 0x84, /**< data blocks */
    S7_AREA_CT = 0x1c, /**< counters: an element is one 2-byte counter */
    S7_AREA_TM = 0x1d  /**< timers: an element is one 2-byte timer */
} s7_area;

/** Block types, by their S7 code (python-snap7's Block). */
typedef enum s7_block_type {
    S7_BLOCK_OB = 0x38,
    S7_BLOCK_DB = 0x41,
    S7_BLOCK_SDB = 0x42,
    S7_BLOCK_FC = 0x43,
    S7_BLOCK_SFC = 0x44,
    S7_BLOCK_FB = 0x45,
    S7_BLOCK_SFB = 0x46
} s7_block_type;

/** True when `code` is one of the seven block type codes. */
bool s7_block_type_valid(unsigned code);
/** True when `area` is one of the six area codes. */
bool s7_area_valid(unsigned area);
/** Bytes per element of an area: 2 for counters and timers, else 1. */
size_t s7_area_element_size(s7_area area);

/** The largest section (parameters or data) and the most items in one request. */
#define S7_MAX_SECTION 65535u
#define S7_MAX_ITEMS 20u

/** A decoded JOB PDU (or USER_DATA request); the sections point into the input. */
typedef struct s7_job {
    uint16_t reference;
    const uint8_t *parameters;
    size_t parameters_size;
    const uint8_t *data;
    size_t data_size;
} s7_job;

/** A decoded ACK or ACK_DATA PDU; the sections point into the input. */
typedef struct s7_response {
    uint8_t pdu_type;
    uint16_t reference;
    uint8_t error_class;
    uint8_t error_code;
    const uint8_t *parameters;
    size_t parameters_size;
    const uint8_t *data;
    size_t data_size;
} s7_response;

/** Encode a JOB PDU with these sections. */
s7_status s7_encode_job(uint16_t reference, const uint8_t *parameters, size_t parameters_size, const uint8_t *data,
                        size_t data_size, s7_bytes *out);
/** Decode exactly one JOB PDU: the section lengths must cover the input exactly. */
s7_status s7_decode_job(const uint8_t *pdu, size_t size, s7_job *job);
/** Encode an ACK_DATA PDU with a clear error class and code. */
s7_status s7_encode_ack_data(uint16_t reference, const uint8_t *parameters, size_t parameters_size,
                             const uint8_t *data, size_t data_size, s7_bytes *out);
/** Decode exactly one ACK or ACK_DATA PDU. */
s7_status s7_decode_response(const uint8_t *pdu, size_t size, s7_response *response);
/** Check that a response answers the job `reference` with `function`: reference, then a clear
 * error status (else S7_ERR_PLC), then ACK_DATA, then the first parameter byte. */
s7_status s7_validate_response(const s7_response *response, uint16_t reference, uint8_t function);
/** As s7_validate_response(), but a plain ACK is accepted too (PLC control acknowledgements). */
s7_status s7_validate_acknowledgement(const s7_response *response, uint16_t reference, uint8_t function);
/** The PDU reference at offsets 4-5 of any S7 PDU. */
s7_status s7_pdu_reference(const uint8_t *pdu, size_t size, uint16_t *reference);

/** Setup communication: the negotiated parameters. */
typedef struct s7_setup {
    uint16_t max_amq_caller;
    uint16_t max_amq_callee;
    uint16_t pdu_length;
} s7_setup;
s7_status s7_encode_setup_communication(uint16_t reference, const s7_setup *setup, s7_bytes *out);
/** Decode the setup reply; a PDU length below 240 is refused. */
s7_status s7_decode_setup_communication(const s7_response *response, uint16_t reference, s7_setup *setup);

/** A range of an area: `count` elements from element `start` (bytes for DB, I, Q, M; counter or
 * timer numbers for CT and TM). `db_number` must be 0 outside data blocks. */
typedef struct s7_range {
    s7_area area;
    uint16_t db_number;
    uint32_t start;
    uint32_t count;
} s7_range;

/** The 12-byte item address of a range; refuses a count of 0 or above 65535 and addresses beyond
 * 24 bits. */
s7_status s7_encode_item_address(const s7_range *range, uint8_t out[12]);
/** A read of one range. */
s7_status s7_encode_read(uint16_t reference, const s7_range *range, s7_bytes *out);
/** A read of 1 to 20 ranges. */
s7_status s7_encode_read_many(uint16_t reference, const s7_range *ranges, size_t count, s7_bytes *out);
/** A write of one range; `size` must be count times the element size. */
s7_status s7_encode_write(uint16_t reference, const s7_range *range, const uint8_t *payload, size_t size,
                          s7_bytes *out);
/** One item of a multi-item write. */
typedef struct s7_write_item {
    s7_range range;
    const uint8_t *payload;
    size_t size;
} s7_write_item;
/** A write of 1 to 20 items; odd payloads are padded between items. */
s7_status s7_encode_write_many(uint16_t reference, const s7_write_item *items, size_t count, s7_bytes *out);
/** A read of `size` bytes of DB `db_number` at byte `start`. */
s7_status s7_encode_db_read(uint16_t reference, uint16_t db_number, uint32_t start, uint32_t size, s7_bytes *out);

/** Decode the reply to a single-range read of `expected_size` bytes; `payload` points into it. */
s7_status s7_decode_read(const s7_response *response, uint16_t reference, s7_area area, size_t expected_size,
                         const uint8_t **payload);
/** One result of a multi-item read: `return_code` 0xff with the payload, or a PLC failure code. */
typedef struct s7_read_result {
    uint8_t return_code;
    const uint8_t *data;
    size_t size;
} s7_read_result;
/** Decode the reply to s7_encode_read_many() of these ranges, one result per range, in order. */
s7_status s7_decode_read_many(const s7_response *response, uint16_t reference, const s7_range *ranges, size_t count,
                              s7_read_result *results);
/** Decode a write acknowledgement of `count` items: one return code per item (0xff success). */
s7_status s7_decode_write_many(const s7_response *response, uint16_t reference, size_t count, uint8_t *codes);
/** Decode a single-item write acknowledgement; a failure code is S7_ERR_PLC with it in `code`. */
s7_status s7_decode_write(const s7_response *response, uint16_t reference, uint8_t *code);

/* --- reads and writes with a word length (python-snap7's read_area/write_area) ---------- */

/** The word length of an item (python-snap7's S7WordLen): the unit of its start and count. */
typedef enum s7_word_length {
    S7_WL_BIT = 0x01,     /**< start is a bit address (byte * 8 + bit); each element is one byte holding 0 or 1 */
    S7_WL_BYTE = 0x02,
    S7_WL_CHAR = 0x03,
    S7_WL_WORD = 0x04,
    S7_WL_INT = 0x05,
    S7_WL_DWORD = 0x06,
    S7_WL_DINT = 0x07,
    S7_WL_REAL = 0x08,
    S7_WL_COUNTER = 0x1c, /**< start is a counter number */
    S7_WL_TIMER = 0x1d    /**< start is a timer number */
} s7_word_length;

/** Bytes per element of a word length (0 for an unknown one). */
size_t s7_word_length_size(s7_word_length word_length);
/** The word length python-snap7 uses for an area when none is given: TIMER, COUNTER or BYTE. */
s7_word_length s7_area_word_length(s7_area area);
/** Whether `count` elements from `start` fit the 24-bit address field (python-snap7's check_address_range). */
s7_status s7_check_address_range(uint32_t start, s7_word_length word_length, uint64_t count);
/** python-snap7's build_read_request: one item of `count` elements (at most 65535). */
s7_status s7_encode_read_wl(uint16_t reference, s7_area area, uint16_t db_number, uint32_t start,
                            s7_word_length word_length, uint32_t count, s7_bytes *out);
/** python-snap7's build_write_request: `size` must be a multiple of the element size. */
s7_status s7_encode_write_wl(uint16_t reference, s7_area area, uint16_t db_number, uint32_t start,
                             s7_word_length word_length, const uint8_t *data, size_t size, s7_bytes *out);
/** python-snap7's extract_read_data: the reply to s7_encode_read_wl() of `count` elements; a failed item
 * is S7_ERR_PLC with its return code in `*item_code`. */
s7_status s7_decode_read_wl(const s7_response *response, uint16_t reference, s7_word_length word_length,
                            uint32_t count, const uint8_t **payload, size_t *size, uint8_t *item_code);
/** python-snap7's build_multi_read_request: byte items `(area, db, start, length)`. */
s7_status s7_encode_multi_read(uint16_t reference, const s7_range *ranges, size_t count, s7_bytes *out);
/** python-snap7's extract_multi_read_data: one payload per item; a failed item is S7_ERR_PLC with its index in
 * `*failed` and its return code in `*item_code`. */
s7_status s7_decode_multi_read(const s7_response *response, uint16_t reference, size_t count, const uint8_t **data,
                               size_t *sizes, size_t *failed, uint8_t *item_code);

/* --- USER_DATA ------------------------------------------------------------------------ */

/** A USER_DATA PDU with these sections. */
s7_status s7_encode_userdata(uint16_t reference, const uint8_t *parameters, size_t parameters_size,
                             const uint8_t *data, size_t data_size, s7_bytes *out);
/** Decode a USER_DATA request (the layout of a job with PDU type 7). */
s7_status s7_decode_userdata_request(const uint8_t *pdu, size_t size, s7_job *job);

/** A decoded USER_DATA response; `payload` points into the input. */
typedef struct s7_userdata_response {
    uint16_t reference;
    uint8_t group;
    uint8_t subfunction;
    uint8_t sequence;
    uint8_t data_unit_reference;
    bool more;
    uint16_t error;
    uint8_t return_code;
    uint8_t transport_size;
    const uint8_t *payload;
    size_t payload_size;
} s7_userdata_response;

/** Decode a USER_DATA response to the request `reference` of `group` and `subfunction`. A PLC
 * refusal is S7_ERR_PLC with the refusal's code in `response->error` (or the item code in
 * `response->return_code`). */
s7_status s7_decode_userdata_response(const uint8_t *pdu, size_t size, uint16_t reference, uint8_t group,
                                      uint8_t subfunction, s7_userdata_response *response);

s7_status s7_encode_read_szl(uint16_t reference, uint16_t id, uint16_t index, s7_bytes *out);
s7_status s7_encode_read_szl_next(uint16_t reference, uint8_t sequence, s7_bytes *out);
/** A continuation request for any group (python-snap7's build_userdata_followup_request). */
s7_status s7_encode_userdata_next(uint16_t reference, uint8_t group, uint8_t subfunction, uint8_t sequence,
                                  s7_bytes *out);
s7_status s7_encode_read_clock(uint16_t reference, s7_bytes *out);
/** Set the clock to a 10-byte DATE_AND_TIME payload (s7_encode_plc_datetime()). */
s7_status s7_encode_set_clock(uint16_t reference, const uint8_t payload[10], s7_bytes *out);
/** Send an 8-byte encoded password (s7_encode_password()). */
s7_status s7_encode_set_password(uint16_t reference, const uint8_t encoded[8], s7_bytes *out);
s7_status s7_encode_clear_password(uint16_t reference, s7_bytes *out);
s7_status s7_encode_list_blocks(uint16_t reference, s7_bytes *out);
s7_status s7_encode_list_blocks_of_type(uint16_t reference, unsigned block_type, s7_bytes *out);
s7_status s7_encode_block_info(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out);

/** Encode a session password as python-snap7 does: 1 to 8 ASCII characters. */
s7_status s7_encode_password(const char *password, uint8_t out[8]);

/** An SZL as read_szl assembles it: the header and the record data. */
typedef struct s7_szl {
    uint16_t id;
    uint16_t index;
    uint16_t record_length;
    uint16_t record_count;
    const uint8_t *data;
    size_t size;
} s7_szl;
/** Decode an SZL payload `LENTHDR N_DR records`: the records must be exactly LENTHDR*N_DR bytes. */
s7_status s7_decode_szl(uint16_t id, uint16_t index, const uint8_t *payload, size_t size, s7_szl *szl);

/** A PLC date and time (BCD DATE_AND_TIME); weekday 1 (Sunday) to 7. */
typedef struct s7_datetime {
    int year, month, day, hour, minute, second, millisecond, weekday;
} s7_datetime;
/** The 10-byte clock payload; refuses a date or time out of range (years 1990-2089). */
s7_status s7_encode_plc_datetime(const s7_datetime *value, uint8_t out[10]);
/** Decode the 10-byte clock payload; bytes 0-1 are ignored. */
s7_status s7_decode_plc_datetime(const uint8_t *payload, size_t size, s7_datetime *value);

/* --- PLC control ------------------------------------------------------------------------ */

s7_status s7_encode_plc_stop(uint16_t reference, s7_bytes *out);
s7_status s7_encode_plc_hot_start(uint16_t reference, s7_bytes *out);
s7_status s7_encode_plc_cold_start(uint16_t reference, s7_bytes *out);
s7_status s7_encode_compress(uint16_t reference, s7_bytes *out);
s7_status s7_encode_copy_ram_to_rom(uint16_t reference, s7_bytes *out);
s7_status s7_encode_delete_block(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out);
s7_status s7_encode_insert_block(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out);
/** Check a PLC control acknowledgement (ACK or ACK_DATA) for `function` (0x28 or 0x29). */
s7_status s7_decode_plc_control(const s7_response *response, uint16_t reference, uint8_t function);

/* --- blocks ------------------------------------------------------------------------------ */

/** The block counts of a list-blocks reply. */
typedef struct s7_block_counts {
    uint16_t ob, fb, fc, sfb, sfc, db, sdb;
} s7_block_counts;
/** Decode the 28-byte list-blocks payload: seven distinct `0x30 TYPE COUNT` records. */
s7_status s7_decode_block_counts(const uint8_t *payload, size_t size, s7_block_counts *counts);
/** One entry of a list-blocks-of-type payload. */
typedef struct s7_block_entry {
    uint16_t number;
    uint8_t flags;
    uint8_t language;
} s7_block_entry;
/** The number of entries of a list-blocks-of-type payload, or an error when it is not a multiple
 * of four bytes. */
s7_status s7_block_entry_count(size_t size, size_t *count);
/** Decode the entries; `entries` has room for s7_block_entry_count() entries. */
s7_status s7_decode_block_entries(const uint8_t *payload, size_t size, s7_block_entry *entries);

/** A block-info reply (python-snap7's TS7BlockInfo fields). */
typedef struct s7_block_info {
    uint8_t block_type;     /**< payload offset 1 */
    uint8_t sub_block_type; /**< payload offset 11 */
    uint16_t number;
    uint8_t language;
    uint8_t flags;
    uint16_t mc7_size;
    uint32_t load_size;
    uint16_t local_data_size;
    uint16_t sbb_size;
    uint16_t checksum;
    uint8_t version;
    uint8_t code_date[6];
    uint8_t interface_date[6];
    char author[9];
    char family[9];
    char header[9];
} s7_block_info;
/** Decode the exactly 78-byte block-info payload. */
s7_status s7_decode_block_info(const uint8_t *payload, size_t size, s7_block_info *info);
/** Block information from a whole block as s7_client_full_upload() returns it, without a PLC (Snap7's
 * Cli_GetPgBlockInfo): the 36-byte compact header, whose load size must equal `size`, the MC7 code and the
 * 56-byte footer with author, family and name. block_type and sub_block_type are both the header's sub-block
 * type (0x0A for a DB), as Snap7 reports it; checksum and version are 0, as Snap7 leaves them; the dates are the header's 6 bytes (milliseconds, days since 1984), as in s7_decode_block_info(). */
s7_status s7_decode_pg_block_info(const uint8_t *block, size_t size, s7_block_info *info);

/* --- upload and download ------------------------------------------------------------------ */

s7_status s7_encode_start_upload(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out);
s7_status s7_encode_upload(uint16_t reference, uint8_t upload_id, s7_bytes *out);
s7_status s7_encode_end_upload(uint16_t reference, uint8_t upload_id, s7_bytes *out);
/** Decode a start-upload reply: the upload id and, with 16 parameter bytes, the load size
 * (`has_load_size`). */
s7_status s7_decode_start_upload(const s7_response *response, uint16_t reference, uint8_t *upload_id,
                                 bool *has_load_size, uint32_t *load_size);
/** Decode one upload fragment: `last` and the data (into the response). */
s7_status s7_decode_upload(const s7_response *response, uint16_t reference, bool *last, const uint8_t **data,
                           size_t *size);
s7_status s7_decode_end_upload(const s7_response *response, uint16_t reference);

/** Request download of a block (loadsize and MC7 size at most 999999). */
s7_status s7_encode_request_download(uint16_t reference, unsigned block_type, uint32_t number, uint32_t load_size,
                                     uint32_t mc7_size, s7_bytes *out);
s7_status s7_decode_request_download(const s7_response *response, uint16_t reference);
/** Check a download service job the PLC sends (function 0x1b download or 0x1c download ended)
 * for this block. */
s7_status s7_validate_download_service(const s7_job *job, uint8_t function, unsigned block_type, uint32_t number);
/** The client's ACK_DATA answer carrying one block fragment. */
s7_status s7_encode_download_fragment(uint16_t reference, bool last, const uint8_t *payload, size_t size,
                                      s7_bytes *out);
/** The client's ACK_DATA answer to download ended. */
s7_status s7_encode_download_ended(uint16_t reference, s7_bytes *out);

#ifdef __cplusplus
}
#endif

#endif
