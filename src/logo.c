#include "s7/logo.h"

#include <stdio.h>

static int is_digit(char c) { return c >= '0' && c <= '9'; }

static s7_status number(const char *s, size_t n, uint32_t *value) {
    if (n == 0) return S7_ERR_MALFORMED;
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (!is_digit(s[i])) return S7_ERR_MALFORMED;
        v = v * 10 + (uint64_t)(s[i] - '0');
        if (v > UINT32_MAX) return S7_ERR_RANGE;
    }
    *value = (uint32_t)v;
    return S7_OK;
}

static s7_status plain(const char *s, size_t n, s7_logo_address *a) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '.') continue;
        size_t bytes = i, bits = n - i - 1;
        if (bytes > 4) return S7_ERR_MALFORMED;
        uint32_t byte;
        s7_status st = number(s, bytes, &byte);
        if (st != S7_OK) return st;
        if (bits != 1 || s[i + 1] < '0' || s[i + 1] > '7') return S7_ERR_MALFORMED;
        a->kind = S7_LOGO_BIT;
        a->start = 8 * byte + (uint32_t)(s[i + 1] - '0');
        return S7_OK;
    }
    a->kind = S7_LOGO_BYTE;
    return number(s, n, &a->start);
}

s7_status s7_logo_parse(const char *text, size_t length, s7_logo_address *address) {
    if (!text || !address) return S7_ERR_ARGUMENT;
    if (length == 0 || text[0] != 'V') return S7_ERR_MALFORMED;
    const char *s = text + 1;
    size_t n = length - 1;
    if (n > 0 && (s[0] == 'W' || s[0] == 'D')) {
        address->kind = s[0] == 'W' ? S7_LOGO_WORD : S7_LOGO_DWORD;
        return number(s + 1, n - 1, &address->start);
    }
    return plain(s, n, address);
}

s7_status s7_logo_render(const s7_logo_address *a, char *out, size_t capacity, size_t *length) {
    if (!a || !out) return S7_ERR_ARGUMENT;
    int n;
    switch (a->kind) {
    case S7_LOGO_BIT: n = snprintf(out, capacity, "V%u.%u", (unsigned)(a->start / 8), (unsigned)(a->start % 8)); break;
    case S7_LOGO_BYTE: n = snprintf(out, capacity, "V%u", (unsigned)a->start); break;
    case S7_LOGO_WORD: n = snprintf(out, capacity, "VW%u", (unsigned)a->start); break;
    case S7_LOGO_DWORD: n = snprintf(out, capacity, "VD%u", (unsigned)a->start); break;
    default: return S7_ERR_ARGUMENT;
    }
    if (n < 0 || (size_t)n >= capacity) return S7_ERR_RANGE;
    if (length) *length = (size_t)n;
    return S7_OK;
}

void s7_logo_access(const s7_logo_address *a, uint32_t *offset, size_t *size) {
    uint32_t o = a->kind == S7_LOGO_BIT ? a->start / 8 : a->start;
    size_t z = a->kind == S7_LOGO_WORD ? 2 : a->kind == S7_LOGO_DWORD ? 4 : 1;
    if (offset) *offset = o;
    if (size) *size = z;
}

s7_status s7_logo_decode(const s7_logo_address *a, const uint8_t *data, size_t size, int32_t *value) {
    if (!a || !value || (size && !data)) return S7_ERR_ARGUMENT;
    size_t want;
    s7_logo_access(a, NULL, &want);
    if (size != want) return S7_ERR_ARGUMENT;
    switch (a->kind) {
    case S7_LOGO_BIT: *value = (data[0] >> (a->start % 8)) & 1; break;
    case S7_LOGO_BYTE: *value = data[0]; break;
    case S7_LOGO_WORD: *value = (int16_t)(uint16_t)((unsigned)data[0] << 8 | data[1]); break;
    default:
        *value = (int32_t)((uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 | (uint32_t)data[2] << 8 | data[3]);
        break;
    }
    return S7_OK;
}

s7_status s7_logo_encode(const s7_logo_address *a, int64_t value, uint8_t current, uint8_t out[4], size_t *size) {
    if (!a || !out || !size) return S7_ERR_ARGUMENT;
    uint8_t mask = (uint8_t)(1u << (a->start % 8));
    switch (a->kind) {
    case S7_LOGO_BIT:
        out[0] = value > 0 ? (uint8_t)(current | mask) : (uint8_t)(current & ~mask);
        *size = 1;
        return S7_OK;
    case S7_LOGO_BYTE:
        if (value < 0 || value > 255) return S7_ERR_RANGE;
        out[0] = (uint8_t)value;
        *size = 1;
        return S7_OK;
    case S7_LOGO_WORD: {
        if (value < -32768 || value > 32767) return S7_ERR_RANGE;
        uint16_t u = (uint16_t)value;
        out[0] = (uint8_t)(u >> 8);
        out[1] = (uint8_t)u;
        *size = 2;
        return S7_OK;
    }
    case S7_LOGO_DWORD: {
        if (value < INT32_MIN || value > INT32_MAX) return S7_ERR_RANGE;
        uint32_t u = (uint32_t)value;
        for (int i = 0; i < 4; i++) out[i] = (uint8_t)(u >> (24 - 8 * i));
        *size = 4;
        return S7_OK;
    }
    }
    return S7_ERR_ARGUMENT;
}
