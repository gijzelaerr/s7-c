#include "s7/values.h"

#include <stdlib.h>

#include "buffer.h"

static bool leap(int year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); }

static int days_in_month(int year, int month) {
    if (month == 2) return leap(year) ? 29 : 28;
    if (month == 4 || month == 6 || month == 9 || month == 11) return 30;
    return 31;
}

static bool valid_date(int year, int month, int day) {
    return month >= 1 && month <= 12 && day >= 1 && day <= days_in_month(year, month);
}

static bool unbcd(uint8_t b, int *out) {
    if (b / 16 > 9 || b % 16 > 9) return false;
    *out = b / 16 * 10 + b % 16;
    return true;
}

static uint8_t bcd(int n) { return (uint8_t)(n / 10 * 16 + n % 10); }

static bool dt_valid(const s7_dt *v) {
    return v->year >= 1990 && v->year <= 2089 && valid_date(v->year, v->month, v->day) && v->hour >= 0 &&
           v->hour < 24 && v->minute >= 0 && v->minute < 60 && v->second >= 0 && v->second < 60 &&
           v->millisecond >= 0 && v->millisecond < 1000 && v->weekday >= 0 && v->weekday < 16;
}

s7_status s7_decode_dt(const uint8_t *d, size_t size, s7_dt *v) {
    if (size != 8) return size < 8 ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
    int yy, ms;
    if (!unbcd(d[0], &yy) || !unbcd(d[1], &v->month) || !unbcd(d[2], &v->day) || !unbcd(d[3], &v->hour) ||
        !unbcd(d[4], &v->minute) || !unbcd(d[5], &v->second) || !unbcd(d[6], &ms))
        return S7_ERR_MALFORMED;
    v->year = yy < 90 ? 2000 + yy : 1900 + yy;
    v->millisecond = ms * 10 + d[7] / 16;
    v->weekday = d[7] % 16;
    if (d[7] / 16 > 9 || !dt_valid(v)) return S7_ERR_MALFORMED;
    return S7_OK;
}

s7_status s7_encode_dt(const s7_dt *v, uint8_t out[8]) {
    if (!dt_valid(v)) return S7_ERR_RANGE;
    out[0] = bcd(v->year >= 2000 ? v->year - 2000 : v->year - 1900);
    out[1] = bcd(v->month);
    out[2] = bcd(v->day);
    out[3] = bcd(v->hour);
    out[4] = bcd(v->minute);
    out[5] = bcd(v->second);
    out[6] = bcd(v->millisecond / 10);
    out[7] = (uint8_t)(v->millisecond % 10 * 16 + v->weekday);
    return S7_OK;
}

static uint64_t dtl_key(int month, int day, int hour, int minute, int second, uint32_t ns) {
    return (((((uint64_t)month * 32 + (uint64_t)day) * 24 + (uint64_t)hour) * 60 + (uint64_t)minute) * 60 +
            (uint64_t)second) * 1000000000u + ns;
}

static bool dtl_valid(const s7_dtl *v) {
    if (v->year < 1970 || v->year > 2262 || !valid_date(v->year, v->month, v->day)) return false;
    if (v->weekday < 1 || v->weekday > 7 || v->hour < 0 || v->hour > 23 || v->minute < 0 || v->minute > 59 ||
        v->second < 0 || v->second > 59 || v->nanosecond >= 1000000000u)
        return false;
    return v->year < 2262 || dtl_key(v->month, v->day, v->hour, v->minute, v->second, v->nanosecond) <=
                                 dtl_key(4, 11, 23, 47, 16, 854775807u);
}

s7_status s7_decode_dtl(const uint8_t *d, size_t size, s7_dtl *v) {
    if (size != 12) return size < 12 ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
    v->year = s7_get_u16(d);
    v->month = d[2];
    v->day = d[3];
    v->weekday = d[4];
    v->hour = d[5];
    v->minute = d[6];
    v->second = d[7];
    v->nanosecond = s7_get_u32(d + 8);
    return dtl_valid(v) ? S7_OK : S7_ERR_MALFORMED;
}

s7_status s7_encode_dtl(const s7_dtl *v, uint8_t out[12]) {
    if (!dtl_valid(v)) return S7_ERR_RANGE;
    s7_put_u16(out, (uint16_t)v->year);
    out[2] = (uint8_t)v->month;
    out[3] = (uint8_t)v->day;
    out[4] = (uint8_t)v->weekday;
    out[5] = (uint8_t)v->hour;
    out[6] = (uint8_t)v->minute;
    out[7] = (uint8_t)v->second;
    s7_put_u32(out + 8, v->nanosecond);
    return S7_OK;
}

static uint64_t be(const uint8_t *d, size_t k) {
    uint64_t v = 0;
    for (size_t i = 0; i < k; i++) v = v << 8 | d[i];
    return v;
}

static s7_status exact(size_t size, size_t k) {
    if (size == k) return S7_OK;
    return size < k ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
}

s7_status s7_decode_date(const uint8_t *d, size_t size, uint32_t *days) {
    S7_TRY(exact(size, 2));
    *days = (uint32_t)be(d, 2);
    return *days <= 65378 ? S7_OK : S7_ERR_MALFORMED;
}

s7_status s7_decode_tod(const uint8_t *d, size_t size, uint32_t *ms) {
    S7_TRY(exact(size, 4));
    *ms = (uint32_t)be(d, 4);
    return *ms <= 86399999u ? S7_OK : S7_ERR_MALFORMED;
}

s7_status s7_decode_ltod(const uint8_t *d, size_t size, uint64_t *ns) {
    S7_TRY(exact(size, 8));
    *ns = be(d, 8);
    return *ns <= 86399999999999u ? S7_OK : S7_ERR_MALFORMED;
}

s7_status s7_decode_ldt(const uint8_t *d, size_t size, uint64_t *ns) {
    S7_TRY(exact(size, 8));
    *ns = be(d, 8);
    return *ns <= 9223372036854775807u ? S7_OK : S7_ERR_MALFORMED;
}

s7_status s7_decode_char(const uint8_t *d, size_t size, uint32_t *code) {
    S7_TRY(exact(size, 1));
    *code = d[0];
    return S7_OK;
}

s7_status s7_decode_wchar(const uint8_t *d, size_t size, uint32_t *code) {
    S7_TRY(exact(size, 2));
    *code = (uint32_t)be(d, 2);
    return *code < 0xd800 || *code > 0xdfff ? S7_OK : S7_ERR_MALFORMED;
}

static const uint32_t s5_base_ms[4] = {10, 100, 1000, 10000};

s7_status s7_decode_s5time(const uint8_t *d, size_t size, uint32_t *ms) {
    S7_TRY(exact(size, 2));
    if (d[0] % 16 > 9 || d[1] / 16 > 9 || d[1] % 16 > 9) return S7_ERR_MALFORMED;
    *ms = (uint32_t)(d[0] % 16 * 100 + d[1] / 16 * 10 + d[1] % 16) * s5_base_ms[d[0] / 16 % 4];
    return S7_OK;
}

void s7_encode_s5time(uint32_t ms, uint8_t out[2]) {
    unsigned base = ms / 10 <= 999 ? 0 : ms / 100 <= 999 ? 1 : ms / 1000 <= 999 ? 2 : 3;
    uint32_t count = ms / s5_base_ms[base];
    out[0] = (uint8_t)(base * 16 + count / 100);
    out[1] = (uint8_t)(count / 10 % 10 * 16 + count % 10);
}

s7_status s7_decode_time(const uint8_t *d, size_t size, int32_t *ms) {
    S7_TRY(exact(size, 4));
    *ms = (int32_t)(uint32_t)be(d, 4);
    return S7_OK;
}

s7_status s7_decode_ltime(const uint8_t *d, size_t size, int64_t *ns) {
    S7_TRY(exact(size, 8));
    *ns = (int64_t)be(d, 8);
    return S7_OK;
}

void s7_values_free(s7_value *values, size_t count) {
    if (values == NULL) return;
    for (size_t i = 0; i < count; i++) {
        free(values[i].chars);
        free(values[i].units);
    }
    free(values);
}
