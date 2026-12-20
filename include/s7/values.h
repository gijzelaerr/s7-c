/**
 * @file
 * Typed values: the date, time and character types python-snap7's `snap7.util` reads and
 * writes (as s7-lean's DateTime model checks them), and the value type of tags.
 */
#ifndef S7_VALUES_H
#define S7_VALUES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** DATE_AND_TIME (DT), eight BCD bytes; weekday 1 (Sunday) to 7 as the PLC writes it. */
typedef struct s7_dt {
    int year, month, day, hour, minute, second, millisecond, weekday;
} s7_dt;

/** DTL, twelve binary bytes. */
typedef struct s7_dtl {
    int year, month, day, weekday, hour, minute, second;
    uint32_t nanosecond;
} s7_dtl;

/** DT: years 1990-2089, a valid date and time, weekday 0-15. */
s7_status s7_decode_dt(const uint8_t *data, size_t size, s7_dt *value);
s7_status s7_encode_dt(const s7_dt *value, uint8_t out[8]);
/** DTL: years 1970-2262 (up to 2262-04-11 23:47:16.854775807), weekday 1-7. */
s7_status s7_decode_dtl(const uint8_t *data, size_t size, s7_dtl *value);
s7_status s7_encode_dtl(const s7_dtl *value, uint8_t out[12]);
/** DATE: days since 1990-01-01, at most 65378 (2168-12-31). */
s7_status s7_decode_date(const uint8_t *data, size_t size, uint32_t *days);
/** TIME_OF_DAY: milliseconds since midnight, below 86400000. */
s7_status s7_decode_tod(const uint8_t *data, size_t size, uint32_t *ms);
/** LTIME_OF_DAY: nanoseconds since midnight, below 86400000000000. */
s7_status s7_decode_ltod(const uint8_t *data, size_t size, uint64_t *ns);
/** LDT: nanoseconds since 1970-01-01, at most 2^63-1. */
s7_status s7_decode_ldt(const uint8_t *data, size_t size, uint64_t *ns);
/** CHAR: one byte. */
s7_status s7_decode_char(const uint8_t *data, size_t size, uint32_t *code);
/** WCHAR: one UTF-16 unit that is not a surrogate. */
s7_status s7_decode_wchar(const uint8_t *data, size_t size, uint32_t *code);
/** S5TIME: a time base and three BCD digits, in milliseconds. */
s7_status s7_decode_s5time(const uint8_t *data, size_t size, uint32_t *ms);
/** The S5TIME bytes of `ms` (the coarsest base that holds it, rounded down). */
void s7_encode_s5time(uint32_t ms, uint8_t out[2]);
/** TIME: signed milliseconds, four bytes. */
s7_status s7_decode_time(const uint8_t *data, size_t size, int32_t *ms);
/** LTIME: signed nanoseconds, eight bytes. */
s7_status s7_decode_ltime(const uint8_t *data, size_t size, int64_t *ns);

/** The kind of a tag value. */
typedef enum s7_value_kind {
    S7_VALUE_BOOL,     /**< BOOL: `b` */
    S7_VALUE_UNSIGNED, /**< BYTE, USINT, CHAR, UINT, WORD, WCHAR, DATE, S5TIME (ms), UDINT, DWORD, TOD, ULINT,
                            LWORD, LTOD, LDT: `u`; also the IEEE 754 bits of a REAL or LREAL to write */
    S7_VALUE_SIGNED,   /**< SINT, INT, DINT, LINT, TIME (ms), LTIME (ns): `i` */
    S7_VALUE_FLOAT,    /**< REAL, LREAL: `f`, and their bits in `u` */
    S7_VALUE_DT,       /**< DT: `dt` */
    S7_VALUE_DTL,      /**< DTL: `dtl` */
    S7_VALUE_CHARS,    /**< STRING, FSTRING: `chars` (latin-1 bytes) of `length` */
    S7_VALUE_WCHARS    /**< WSTRING: `units` (UTF-16 code units) of `length` */
} s7_value_kind;

/** One value of a tag. Decoded CHARS and WCHARS own their arrays (s7_values_free()). */
typedef struct s7_value {
    s7_value_kind kind;
    bool b;
    uint64_t u;
    int64_t i;
    double f;
    s7_dt dt;
    s7_dtl dtl;
    uint8_t *chars;
    uint16_t *units;
    size_t length;
} s7_value;

/** Release decoded values (their strings and the array). Safe on NULL. */
void s7_values_free(s7_value *values, size_t count);

#ifdef __cplusplus
}
#endif

#endif
