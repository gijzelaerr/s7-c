/**
 * @file
 * python-snap7's DB specification text (`snap7.util.db.parse_specification`): one member a line,
 * the byte index (`4`, `4.0`, `0.3` for a BOOL), the name and the type, as TIA Portal's data
 * block view lists them, and where `Row.get_value` reads each member.
 */
#ifndef S7_DB_H
#define S7_DB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** One member: slices of the specification's own copy of the text (not NUL-terminated). */
typedef struct s7_db_spec_entry {
    const char *name;
    size_t name_length;
    const char *index;
    size_t index_length;
    const char *type;
    size_t type_length;
} s7_db_spec_entry;

/** A parsed specification; release it with s7_db_spec_free(). */
typedef struct s7_db_spec {
    s7_db_spec_entry *entries;
    size_t count;
    char *text;
} s7_db_spec;

/** Parse UTF-8 text: lines split at `\n`, empty lines and `#` comments skipped, the rest must read
 * `INDEX NAME TYPE` (python-snap7's regular expression, after strip()); other lines are skipped, and
 * a later line with the same name replaces the earlier one in place, as a Python dict does.
 * S7_ERR_MALFORMED for text that is not UTF-8. */
s7_status s7_parse_db_specification(const char *text, size_t length, s7_db_spec *spec);
void s7_db_spec_free(s7_db_spec *spec);

/** Where Row.get_value reads an entry: the byte and, for a BOOL, the bit of `byte.bit`;
 * S7_ERR_MALFORMED when it refuses a BOOL index without one dot, S7_ERR_RANGE when a number
 * does not fit 64 bits. */
s7_status s7_db_spec_offset(const s7_db_spec_entry *entry, uint64_t *byte, uint64_t *bit, bool *has_bit);

/** True when the bytes are valid UTF-8 (no overlong forms, surrogates or values past U+10FFFF). */
bool s7_utf8_valid(const uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif
