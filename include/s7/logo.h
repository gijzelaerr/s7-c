/* LOGO! VM addresses (V10.3, VB5, VW20, VD8) as python-snap7's LOGO! client reads them. */
#ifndef S7_LOGO_H
#define S7_LOGO_H

#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { S7_LOGO_BIT, S7_LOGO_BYTE, S7_LOGO_WORD, S7_LOGO_DWORD } s7_logo_kind;

/* The kind and the start: 8 * byte + bit for a bit address, the byte otherwise. */
typedef struct {
    s7_logo_kind kind;
    uint32_t start;
} s7_logo_address;

/* Parse a VM address ("V10.3", "V5", "VW20", "VD8"). A bit address has at most four byte digits. */
s7_status s7_logo_parse(const char *text, size_t length, s7_logo_address *address);

/* Write the address without leading zeros; *length gets its length (no NUL is counted). */
s7_status s7_logo_render(const s7_logo_address *address, char *out, size_t capacity, size_t *length);

/* The DB 1 byte range a read or write touches: a bit is read and written as its whole byte. */
void s7_logo_access(const s7_logo_address *address, uint32_t *offset, size_t *size);

/* The value in the bytes of s7_logo_access: the bit, the unsigned byte, or a signed big-endian
   word or double word. S7_ERR_ARGUMENT when size is not the access size. */
s7_status s7_logo_decode(const s7_logo_address *address, const uint8_t *data, size_t size, int32_t *value);

/* The bytes to write for value. A bit write takes the byte it read first (current) and sets the bit
   when value > 0, clears it otherwise. S7_ERR_RANGE when value does not fit the kind. */
s7_status s7_logo_encode(const s7_logo_address *address, int64_t value, uint8_t current, uint8_t out[4],
                         size_t *size);

#ifdef __cplusplus
}
#endif

#endif
