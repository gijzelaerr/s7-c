/**
 * @file
 * Tag addresses as python-snap7's `snap7.tags` parses and renders them: PLC4X / STEP 7
 * (`DB1.DBX0.0:BOOL`, `DB1:10:REAL[5]`, `MW20:WORD`) and nodeS7 (`DB1,X0.0`, `DB1,S10.20`,
 * `M10.5`, `IW22`), and the values in a tag's bytes as `decode_tag` and `encode_tag` read and
 * write them. The rules are those of s7-lean's TagAddress, TagRender and TagValue models.
 */
#ifndef S7_TAGS_H
#define S7_TAGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/protocol.h"
#include "s7/status.h"
#include "s7/values.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The longest datatype text a tag holds (without the terminating NUL). */
#define S7_TAG_DATATYPE_MAX 63

/** A parsed tag: `count` elements of `datatype` at `offset` (and `bit`) of an area. */
typedef struct s7_tag {
    s7_area area;      /**< S7_AREA_DB, S7_AREA_MK, S7_AREA_PE or S7_AREA_PA */
    uint32_t db;       /**< DB number; 0 outside data blocks */
    uint32_t offset;   /**< byte offset */
    uint32_t bit;      /**< bit of a BOOL, else 0 */
    uint32_t count;    /**< number of elements, at least 1 */
    char datatype[S7_TAG_DATATYPE_MAX + 1]; /**< upper case, e.g. "REAL", "STRING[20]"; NUL-terminated */
    size_t datatype_length; /**< its length: python-snap7 lets a datatype hold a NUL; 0 means strlen() */
} s7_tag;

/** The dialect an address was written in. */
typedef enum s7_tag_dialect { S7_TAG_PLC4X, S7_TAG_NODES7 } s7_tag_dialect;

/** Parse a PLC4X address (`text` of `length` bytes, ASCII). */
s7_status s7_parse_plc4x(const char *text, size_t length, s7_tag *tag);
/** Parse a nodeS7 address. */
s7_status s7_parse_nodes7(const char *text, size_t length, s7_tag *tag);
/** python-snap7's parse_tag: a `,` selects nodeS7, a `:` PLC4X; without either, `strict`
 * refuses the address and otherwise nodeS7 reads it. `strict` also refuses a type without a
 * known size. `dialect` may be NULL. */
s7_status s7_parse_tag(const char *text, size_t length, bool strict, s7_tag *tag, s7_tag_dialect *dialect);

/** The number of bytes the tag covers (python-snap7's Tag.size); S7_ERR_UNSUPPORTED for a type
 * without a known size. */
s7_status s7_tag_size(const s7_tag *tag, size_t *size);

/** The tag's PLC4X text (`str()` of a PLC4X tag), NUL-terminated into `out` of `capacity` bytes;
 * S7_ERR_RANGE when it does not fit. The text is strlen(out) long unless the datatype holds a NUL:
 * pass `length` to learn its length then (NULL otherwise). */
s7_status s7_render_plc4x(const s7_tag *tag, char *out, size_t capacity, size_t *length);
/** The tag's nodeS7 text; S7_ERR_UNSUPPORTED for a tag nodeS7 cannot name (an array, an
 * FSTRING, a type without a nodeS7 typecode). */
s7_status s7_render_nodes7(const s7_tag *tag, char *out, size_t capacity);

/** Decode a tag's bytes (exactly s7_tag_size() of them) into `count` values, which the caller
 * releases with s7_values_free(). */
s7_status s7_decode_tag(const s7_tag *tag, const uint8_t *data, size_t size, s7_value **values, size_t *count);
/** Encode `count` values (the tag's count) into the bytes to write. `current` is what the tag
 * holds now (s7_tag_size() bytes): a BOOL tag keeps its other bits; other types ignore it and
 * may pass NULL. */
s7_status s7_encode_tag(const s7_tag *tag, const uint8_t *current, size_t current_size, const s7_value *values,
                        size_t count, s7_bytes *out);

#ifdef __cplusplus
}
#endif

#endif
