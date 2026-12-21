/**
 * @file
 * Typed DB access and process-image forcing: python-snap7's `db_read_*`/`db_write_*`, `force_bit`,
 * `cancel_force` and `read_process_image_partitions`, and the STRING and WSTRING codecs (`get_string`/`set_string`,
 * `get_wstring`/`set_wstring`).
 *
 * STRING characters are Latin-1 bytes and WSTRING characters UTF-16 code units, as in s7_value.
 */
#ifndef S7_TYPED_H
#define S7_TYPED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/client.h"
#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- STRING and WSTRING codecs ---------------------------------------------------------------------------- */

/** The 2 + `max_length` bytes of a STRING[max_length] (0-254) holding `length` Latin-1 characters, padded with
    spaces. S7_ERR_ARGUMENT if `max_length` is over 254 or `length` over `max_length`, S7_ERR_RANGE if `out_size`
    is below 2 + `max_length`. */
s7_status s7_encode_string(const uint8_t *chars, size_t length, size_t max_length, uint8_t *out, size_t out_size);
/** The characters of a STRING: `*chars` points into `data`. S7_ERR_TRUNCATED if `data` ends before them,
    S7_ERR_MALFORMED if the current length is over the maximum or the maximum over 254. */
s7_status s7_decode_string(const uint8_t *data, size_t size, const uint8_t **chars, size_t *length);
/** The 4 + 2 * `max_length` bytes of a WSTRING[max_length] (0-16382) holding `length` UTF-16 code units; the
    unused buffer is zero. S7_ERR_ARGUMENT for a surrogate (a character outside the Basic Multilingual Plane),
    a `max_length` over 16382 or a `length` over `max_length`; S7_ERR_RANGE if `out_size` is too small. */
s7_status s7_encode_wstring(const uint16_t *units, size_t length, size_t max_length, uint8_t *out,
                            size_t out_size);
/** The UTF-16 code units of a WSTRING, copied to `units` (room for `capacity`). S7_ERR_TRUNCATED if `data` ends
    before them, S7_ERR_MALFORMED if the current length is over the maximum or the maximum over 16382,
    S7_ERR_RANGE if `capacity` is too small. */
s7_status s7_decode_wstring(const uint8_t *data, size_t size, uint16_t *units, size_t capacity, size_t *length);

/* --- typed DB access -------------------------------------------------------------------------------------- */

/** Bit `bit_offset` (0-7) of byte `byte_offset` of a data block. */
s7_status s7_client_db_read_bool(s7_client *client, uint16_t db_number, uint32_t byte_offset, unsigned bit_offset,
                                 bool *value);
/** Set or clear one bit: reads the byte, changes the bit and writes the byte back. */
s7_status s7_client_db_write_bool(s7_client *client, uint16_t db_number, uint32_t byte_offset, unsigned bit_offset,
                                  bool value);
s7_status s7_client_db_read_byte(s7_client *client, uint16_t db_number, uint32_t offset, uint8_t *value);
s7_status s7_client_db_write_byte(s7_client *client, uint16_t db_number, uint32_t offset, uint8_t value);
/** INT: 16-bit signed. */
s7_status s7_client_db_read_int(s7_client *client, uint16_t db_number, uint32_t offset, int16_t *value);
s7_status s7_client_db_write_int(s7_client *client, uint16_t db_number, uint32_t offset, int16_t value);
/** UINT: 16-bit unsigned. */
s7_status s7_client_db_read_uint(s7_client *client, uint16_t db_number, uint32_t offset, uint16_t *value);
s7_status s7_client_db_write_uint(s7_client *client, uint16_t db_number, uint32_t offset, uint16_t value);
/** WORD, as UINT. */
s7_status s7_client_db_read_word(s7_client *client, uint16_t db_number, uint32_t offset, uint16_t *value);
s7_status s7_client_db_write_word(s7_client *client, uint16_t db_number, uint32_t offset, uint16_t value);
/** DINT: 32-bit signed. */
s7_status s7_client_db_read_dint(s7_client *client, uint16_t db_number, uint32_t offset, int32_t *value);
s7_status s7_client_db_write_dint(s7_client *client, uint16_t db_number, uint32_t offset, int32_t value);
/** UDINT: 32-bit unsigned. */
s7_status s7_client_db_read_udint(s7_client *client, uint16_t db_number, uint32_t offset, uint32_t *value);
s7_status s7_client_db_write_udint(s7_client *client, uint16_t db_number, uint32_t offset, uint32_t value);
/** DWORD, as UDINT. */
s7_status s7_client_db_read_dword(s7_client *client, uint16_t db_number, uint32_t offset, uint32_t *value);
s7_status s7_client_db_write_dword(s7_client *client, uint16_t db_number, uint32_t offset, uint32_t value);
/** REAL: IEEE 754 single precision. */
s7_status s7_client_db_read_real(s7_client *client, uint16_t db_number, uint32_t offset, float *value);
s7_status s7_client_db_write_real(s7_client *client, uint16_t db_number, uint32_t offset, float value);
/** LREAL: IEEE 754 double precision. */
s7_status s7_client_db_read_lreal(s7_client *client, uint16_t db_number, uint32_t offset, double *value);
s7_status s7_client_db_write_lreal(s7_client *client, uint16_t db_number, uint32_t offset, double value);
/** A STRING: reads its header, then the characters it holds, into `chars` (room for `capacity`, 254 holds any). */
s7_status s7_client_db_read_string(s7_client *client, uint16_t db_number, uint32_t offset, uint8_t *chars,
                                   size_t capacity, size_t *length);
/** Write a STRING[max_length] (python-snap7's default is 254), padded with spaces. */
s7_status s7_client_db_write_string(s7_client *client, uint16_t db_number, uint32_t offset, const uint8_t *chars,
                                    size_t length, size_t max_length);
/** A WSTRING: reads its header, then its whole buffer, into `units` (room for `capacity`). */
s7_status s7_client_db_read_wstring(s7_client *client, uint16_t db_number, uint32_t offset, uint16_t *units,
                                    size_t capacity, size_t *length);
/** Write a WSTRING[max_length] (python-snap7's default is 254). */
s7_status s7_client_db_write_wstring(s7_client *client, uint16_t db_number, uint32_t offset, const uint16_t *units,
                                     size_t length, size_t max_length);

/* --- forcing ---------------------------------------------------------------------------------------------- */

/** One record of SZL 0x0025, "assignment of process image partitions to OBs" (Siemens, S7-300/S7-400 system
    status list). SZL 0x0025 is not a force table: no S7 CPU reports forced bits through an SZL. */
typedef struct s7_process_image_partition {
    uint8_t partition; /**< process image partition number (0 is OB 1's) */
    uint8_t usage;     /**< PPI_use: bit 0 inputs and bit 1 outputs updated by the system for the OB, bit 2 inputs and
                            bit 3 outputs by SYNC_PI/SYNC_PO in a clock-synchronous interrupt OB */
    uint8_t ob;        /**< the OB the partition is assigned to */
} s7_process_image_partition;

/** Set or clear one bit of the inputs (S7_AREA_PE) or outputs (S7_AREA_PA) by a read-modify-write of the process
    image, as python-snap7's force_bit does. It does not use the CPU's force function, and the program may
    overwrite the bit. S7_ERR_ARGUMENT for another area or a bit over 7. */
s7_status s7_client_force_bit(s7_client *client, s7_area area, uint32_t byte_offset, unsigned bit, bool value);
/** Clear a bit set with s7_client_force_bit(). */
s7_status s7_client_cancel_force(s7_client *client, s7_area area, uint32_t byte_offset, unsigned bit);
/** Which process image partitions are assigned to which OBs (SZL 0x0025), as python-snap7's
    read_process_image_partitions reads them. S7-300/S7-400 CPUs answer it; S7-1200/S7-1500 CPUs refuse it
    (S7_ERR_PLC). Release *records with free(). */
s7_status s7_client_read_process_image_partitions(s7_client *client, s7_process_image_partition **records,
                                                  size_t *count);
/** The process image partitions assigned to OB `ob` (SZL 0x0225). Release *records with free(). */
s7_status s7_client_read_ob_process_image_partitions(s7_client *client, uint16_t ob,
                                                     s7_process_image_partition **records, size_t *count);
/** The records of an SZL 0x0025, 0x0125 or 0x0225 payload as s7_client_read_szl() returns it: the LENTHDR/N_DR
    header (LENTHDR 4), then N_DR four-byte records (partition, usage, OB, reserved); bytes after them are ignored.
    S7_ERR_TRUNCATED when the header or a record is missing, S7_ERR_MALFORMED for another record length. Release
    *records with free(). */
s7_status s7_parse_process_image_partitions(const uint8_t *payload, size_t size, s7_process_image_partition **records,
                                            size_t *count);

#ifdef __cplusplus
}
#endif

#endif
