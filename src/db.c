#include "s7/db.h"

#include <stdlib.h>
#include <string.h>

bool s7_utf8_valid(const uint8_t *d, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = d[i];
        size_t extra;
        uint32_t cp;
        if (c < 0x80) {
            i++;
            continue;
        } else if (c >= 0xc2 && c <= 0xdf) {
            extra = 1;
            cp = c & 0x1fu;
        } else if (c >= 0xe0 && c <= 0xef) {
            extra = 2;
            cp = c & 0x0fu;
        } else if (c >= 0xf0 && c <= 0xf4) {
            extra = 3;
            cp = c & 0x07u;
        } else {
            return false;
        }
        if (i + extra >= n) return false;
        for (size_t k = 1; k <= extra; k++) {
            if ((d[i + k] & 0xc0) != 0x80) return false;
            cp = cp << 6 | (d[i + k] & 0x3fu);
        }
        if ((extra == 2 && cp < 0x800) || (extra == 3 && (cp < 0x10000 || cp > 0x10ffff))) return false;
        if (cp >= 0xd800 && cp <= 0xdfff) return false;
        i += extra + 1;
    }
    return true;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\x0b' || c == '\x0c' || c == '\x1c' ||
           c == '\x1d' || c == '\x1e' || c == '\x1f';
}
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

/* Parse one line into `e`; false when the line is skipped. */
static bool parse_line(const char *p, size_t n, s7_db_spec_entry *e) {
    if (n == 0) return false;
    size_t first = 0;
    while (first < n && is_space(p[first])) first++;
    if (first < n && p[first] == '#') return false;
    size_t last = n;
    while (last > first && is_space(p[last - 1])) last--;
    const char *s = p + first;
    size_t m = last - first, a = 0;
    while (a < m && is_digit(s[a])) a++;
    if (a == 0) return false;
    size_t index_end = a;
    if (a < m && s[a] == '.') {
        size_t b = a + 1;
        while (b < m && is_digit(s[b])) b++;
        if (b == a + 1) return false;
        index_end = b;
    }
    const char *r = s + index_end;
    size_t rn = m - index_end;
    if (rn == 0 || !is_space(r[0])) return false;
    size_t type_start = rn;
    while (type_start > 0 && !is_space(r[type_start - 1])) type_start--;
    if (type_start == rn) return false;
    size_t before = type_start, lead = 0;
    while (lead < before && is_space(r[lead])) lead++;
    e->index = s;
    e->index_length = index_end;
    e->type = r + type_start;
    e->type_length = rn - type_start;
    if (lead == before) {
        if (before < 2) return false;
        e->name = r;
        e->name_length = 0;
        return true;
    }
    size_t end = before;
    while (end > lead && is_space(r[end - 1])) end--;
    e->name = r + lead;
    e->name_length = end - lead;
    return true;
}

s7_status s7_parse_db_specification(const char *text, size_t length, s7_db_spec *spec) {
    spec->entries = NULL;
    spec->count = 0;
    spec->text = NULL;
    if (text == NULL && length > 0) return S7_ERR_ARGUMENT;
    if (!s7_utf8_valid((const uint8_t *)text, length)) return S7_ERR_MALFORMED;
    spec->text = malloc(length + 1);
    size_t lines = 1;
    for (size_t i = 0; i < length; i++) lines += text[i] == '\n';
    spec->entries = calloc(lines, sizeof *spec->entries);
    if (spec->text == NULL || spec->entries == NULL) {
        s7_db_spec_free(spec);
        return S7_ERR_NO_MEMORY;
    }
    if (length > 0) memcpy(spec->text, text, length);
    spec->text[length] = '\0';
    size_t start = 0;
    for (size_t i = 0; i <= length; i++) {
        if (i < length && spec->text[i] != '\n') continue;
        s7_db_spec_entry e;
        if (parse_line(spec->text + start, i - start, &e)) {
            size_t at = 0;
            while (at < spec->count && !(spec->entries[at].name_length == e.name_length &&
                                         memcmp(spec->entries[at].name, e.name, e.name_length) == 0))
                at++;
            spec->entries[at] = e;
            if (at == spec->count) spec->count++;
        }
        start = i + 1;
    }
    return S7_OK;
}

void s7_db_spec_free(s7_db_spec *spec) {
    free(spec->entries);
    free(spec->text);
    spec->entries = NULL;
    spec->text = NULL;
    spec->count = 0;
}

static s7_status digits_value(const char *p, size_t n, uint64_t *value) {
    uint64_t v = 0;
    for (size_t i = 0; i < n && is_digit(p[i]); i++) {
        unsigned digit = (unsigned)(p[i] - '0');
        if (v > (UINT64_MAX - digit) / 10) return S7_ERR_RANGE;
        v = v * 10 + digit;
    }
    *value = v;
    return S7_OK;
}

s7_status s7_db_spec_offset(const s7_db_spec_entry *e, uint64_t *byte, uint64_t *bit, bool *has_bit) {
    bool is_bool = e->type_length == 4;
    for (size_t i = 0; i < 4 && is_bool; i++) {
        char c = e->type[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        is_bool = c == "BOOL"[i];
    }
    *bit = 0;
    *has_bit = false;
    if (!is_bool) return digits_value(e->index, e->index_length, byte);
    const char *dot = memchr(e->index, '.', e->index_length);
    if (dot == NULL) return S7_ERR_MALFORMED;
    size_t a = (size_t)(dot - e->index), rest = e->index_length - a - 1;
    if (memchr(dot + 1, '.', rest) != NULL) return S7_ERR_MALFORMED;
    *has_bit = true;
    if (digits_value(e->index, a, byte) != S7_OK) return S7_ERR_RANGE;
    return digits_value(dot + 1, rest, bit);
}
