/* Tag addresses and tag values, after s7-lean's TagAddress, TagRender and TagValue models of
 * python-snap7's snap7.tags. */
#include "s7/tags.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buffer.h"

/* A slice of the (upper-cased, stripped) address text. */
typedef struct span {
    const char *p;
    size_t n;
} span;

static span mk(const char *p, size_t n) {
    span s = {p, n};
    return s;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\x0b' || c == '\x0c' || c == '\x1c' ||
           c == '\x1d' || c == '\x1e' || c == '\x1f';
}
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }

static span strip(span s) {
    while (s.n > 0 && is_space(s.p[0])) {
        s.p++;
        s.n--;
    }
    while (s.n > 0 && is_space(s.p[s.n - 1])) s.n--;
    return s;
}

static bool has(span s, char c) { return s.n > 0 && memchr(s.p, c, s.n) != NULL; }

static bool eq(span s, const char *text) { return strlen(text) == s.n && (s.n == 0 || memcmp(s.p, text, s.n) == 0); }

static bool starts(span s, const char *text) {
    size_t n = strlen(text);
    return s.n >= n && memcmp(s.p, text, n) == 0;
}

static span drop(span s, size_t k) { return k >= s.n ? mk(s.p + s.n, 0) : mk(s.p + k, s.n - k); }

/* Split at the first `c`; false when there is none. */
static bool split_first(span s, char c, span *before, span *after) {
    const char *at = memchr(s.p, c, s.n);
    if (at == NULL) return false;
    *before = mk(s.p, (size_t)(at - s.p));
    *after = mk(at + 1, s.n - (size_t)(at - s.p) - 1);
    return true;
}

/* Split on every `c` into at most `max` parts; returns the number of parts (max + 1 if more). */
static size_t split_all(span s, char c, span *parts, size_t max) {
    size_t count = 0;
    for (;;) {
        span before, after;
        if (count == max) return max + 1;
        if (!split_first(s, c, &before, &after)) {
            parts[count++] = s;
            return count;
        }
        parts[count++] = before;
        s = after;
    }
}

static bool all_digits(span s) {
    for (size_t i = 0; i < s.n; i++)
        if (!is_digit(s.p[i])) return false;
    return true;
}

/* A nonempty decimal number that fits 32 bits. */
static s7_status number(span s, uint32_t *value) {
    if (s.n == 0 || !all_digits(s)) return S7_ERR_MALFORMED;
    uint64_t v = 0;
    for (size_t i = 0; i < s.n; i++) {
        v = v * 10 + (uint64_t)(s.p[i] - '0');
        if (v > UINT32_MAX) return S7_ERR_RANGE;
    }
    *value = (uint32_t)v;
    return S7_OK;
}

static s7_status set_datatype(s7_tag *tag, span s) {
    if (s.n > S7_TAG_DATATYPE_MAX) return S7_ERR_RANGE;
    memcpy(tag->datatype, s.p, s.n);
    tag->datatype[s.n] = '\0';
    tag->datatype_length = s.n;
    return S7_OK;
}

static void set_datatype_text(s7_tag *tag, const char *text) { set_datatype(tag, mk(text, strlen(text))); }

/* The datatype as the tag holds it (it may hold a NUL, as python-snap7 accepts). */
static span dt(const s7_tag *tag) {
    size_t n = tag->datatype_length;
    if (n == 0 || n > S7_TAG_DATATYPE_MAX) {
        n = 0;
        while (n < S7_TAG_DATATYPE_MAX && tag->datatype[n] != '\0') n++;
    }
    return mk(tag->datatype, n);
}

static bool is_text_kind(span s) { return eq(s, "STRING") || eq(s, "WSTRING") || eq(s, "FSTRING"); }

typedef enum text_kind { TEXT_NONE, TEXT_STRING, TEXT_WSTRING, TEXT_FSTRING } text_kind;

/* `KIND[N]` for the three string kinds. */
static text_kind text_type(span s, uint32_t *length) {
    span kind, rest;
    if (!split_first(s, '[', &kind, &rest)) return TEXT_NONE;
    if (!is_text_kind(kind) || rest.n == 0 || rest.p[rest.n - 1] != ']') return TEXT_NONE;
    if (number(mk(rest.p, rest.n - 1), length) != S7_OK) return TEXT_NONE;
    if (eq(kind, "STRING")) return TEXT_STRING;
    if (eq(kind, "WSTRING")) return TEXT_WSTRING;
    return TEXT_FSTRING;
}

static const struct {
    const char *name;
    unsigned size;
} fixed_sizes[] = {{"BOOL", 1},  {"BYTE", 1},  {"SINT", 1},  {"USINT", 1}, {"CHAR", 1},   {"INT", 2},   {"UINT", 2},
                   {"WORD", 2},  {"WCHAR", 2}, {"DATE", 2},  {"S5TIME", 2}, {"DINT", 4},  {"UDINT", 4}, {"DWORD", 4},
                   {"REAL", 4},  {"TIME", 4},  {"TOD", 4},   {"LINT", 8},  {"ULINT", 8},  {"LWORD", 8}, {"LREAL", 8},
                   {"LTIME", 8}, {"LTOD", 8},  {"LDT", 8},   {"DT", 8},    {"DTL", 12}};

static unsigned fixed_size(span datatype) {
    for (size_t i = 0; i < sizeof fixed_sizes / sizeof fixed_sizes[0]; i++)
        if (eq(datatype, fixed_sizes[i].name)) return fixed_sizes[i].size;
    return 0;
}

s7_status s7_tag_size(const s7_tag *tag, size_t *size) {
    uint32_t length;
    uint64_t n;
    switch (text_type(dt(tag), &length)) {
    case TEXT_FSTRING: n = (uint64_t)length * tag->count; break;
    case TEXT_STRING: n = (2 + (uint64_t)length) * tag->count; break;
    case TEXT_WSTRING: n = (4 + 2 * (uint64_t)length) * tag->count; break;
    default:
        if (eq(dt(tag), "BOOL")) {
            n = ((uint64_t)tag->bit + tag->count + 7) / 8;
        } else {
            unsigned k = fixed_size(dt(tag));
            if (k == 0) return S7_ERR_UNSUPPORTED;
            n = (uint64_t)k * tag->count;
        }
    }
    if (n > SIZE_MAX) return S7_ERR_RANGE;
    *size = (size_t)n;
    return S7_OK;
}

/* python-snap7's _parse_type: a datatype and an element count. */
static s7_status parse_type(span part, s7_tag *tag) {
    span t = strip(part), base, rest;
    tag->count = 1;
    if (has(t, '[') && t.n > 0 && t.p[t.n - 1] == ']' && split_first(t, '[', &base, &rest)) {
        uint32_t n;
        S7_TRY(number(mk(rest.p, rest.n - 1), &n));
        if (is_text_kind(base)) return set_datatype(tag, t);
        if (n < 1) return S7_ERR_MALFORMED;
        tag->count = n;
        return set_datatype(tag, base);
    }
    return set_datatype(tag, t);
}

static s7_status parse_offset(span s, uint32_t *offset, uint32_t *bit) {
    *bit = 0;
    if (has(s, '.')) {
        span parts[2];
        if (split_all(s, '.', parts, 2) != 2) return S7_ERR_MALFORMED;
        S7_TRY(number(parts[0], offset));
        return number(parts[1], bit);
    }
    return number(s, offset);
}

static s7_status parse_db_address(span s, uint32_t *offset, uint32_t *bit) {
    *bit = 0;
    if (starts(s, "DBX")) return parse_offset(drop(s, 3), offset, bit);
    if (starts(s, "DBB") || starts(s, "DBW") || starts(s, "DBD")) return number(drop(s, 3), offset);
    return S7_ERR_MALFORMED;
}

static s7_status parse_simple_address(span s, uint32_t *offset, uint32_t *bit) {
    *bit = 0;
    if (s.n > 0 && (s.p[0] == 'B' || s.p[0] == 'W' || s.p[0] == 'D')) return number(drop(s, 1), offset);
    return parse_offset(s, offset, bit);
}

static bool is_bool(const s7_tag *tag) { return eq(dt(tag), "BOOL"); }

static s7_status check_bit(const s7_tag *tag, span part) {
    return has(part, '.') && !is_bool(tag) ? S7_ERR_MALFORMED : S7_OK;
}

static s7_status checked(const s7_tag *tag) { return is_bool(tag) && tag->bit > 7 ? S7_ERR_MALFORMED : S7_OK; }

static s7_status plc4x_upper(span s, s7_tag *tag) {
    if (!has(s, ':')) return S7_ERR_MALFORMED;
    span parts[3];
    size_t n = split_all(s, ':', parts, 3);
    tag->db = 0;
    if (n == 3) {
        if (!starts(parts[0], "DB")) return S7_ERR_MALFORMED;
        tag->area = S7_AREA_DB;
        S7_TRY(number(drop(parts[0], 2), &tag->db));
        S7_TRY(parse_offset(parts[1], &tag->offset, &tag->bit));
        S7_TRY(parse_type(parts[2], tag));
        S7_TRY(check_bit(tag, parts[1]));
        return checked(tag);
    }
    if (n != 2) return S7_ERR_MALFORMED;
    S7_TRY(parse_type(parts[1], tag));
    span addr = parts[0];
    if (addr.n > 0 && addr.p[0] == '%') addr = drop(addr, 1);
    if (starts(addr, "DB")) {
        span db_part, addr_part;
        if (!has(drop(addr, 2), '.') || !split_first(addr, '.', &db_part, &addr_part)) return S7_ERR_MALFORMED;
        tag->area = S7_AREA_DB;
        S7_TRY(number(drop(db_part, 2), &tag->db));
        S7_TRY(parse_db_address(addr_part, &tag->offset, &tag->bit));
        S7_TRY(check_bit(tag, addr_part));
        return checked(tag);
    }
    if (addr.n == 0) return S7_ERR_MALFORMED;
    switch (addr.p[0]) {
    case 'M': tag->area = S7_AREA_MK; break;
    case 'I': tag->area = S7_AREA_PE; break;
    case 'Q': tag->area = S7_AREA_PA; break;
    default: return S7_ERR_MALFORMED;
    }
    S7_TRY(parse_simple_address(drop(addr, 1), &tag->offset, &tag->bit));
    S7_TRY(check_bit(tag, addr));
    return checked(tag);
}

/* The address upper-cased into `buffer` after an ASCII check and the strip. */
static s7_status prepare(const char *text, size_t length, char *buffer, span *out) {
    for (size_t i = 0; i < length; i++)
        if ((unsigned char)text[i] > 0x7f) return S7_ERR_MALFORMED;
    span s = strip(mk(text, length));
    for (size_t i = 0; i < s.n; i++) buffer[i] = s.p[i] >= 'a' && s.p[i] <= 'z' ? (char)(s.p[i] - 32) : s.p[i];
    *out = mk(buffer, s.n);
    return S7_OK;
}

static s7_status with_upper(const char *text, size_t length, s7_tag *tag, s7_status (*parse)(span, s7_tag *)) {
    if (text == NULL && length > 0) return S7_ERR_ARGUMENT;
    char *buffer = malloc(length + 1);
    if (buffer == NULL) return S7_ERR_NO_MEMORY;
    span s;
    s7_status status = prepare(text, length, buffer, &s);
    if (status == S7_OK) {
        memset(tag, 0, sizeof *tag);
        status = parse(s, tag);
    }
    free(buffer);
    return status;
}

s7_status s7_parse_plc4x(const char *text, size_t length, s7_tag *tag) {
    return with_upper(text, length, tag, plc4x_upper);
}

static const struct {
    const char *code;
    const char *name;
} nodes7_types[] = {{"USINT", "USINT"}, {"SINT", "SINT"}, {"ULI", "ULINT"}, {"LI", "LINT"},  {"LW", "LWORD"},
                    {"LR", "LREAL"},   {"WS", "WSTRING"}, {"DI", "DINT"}, {"DW", "DWORD"}, {"X", "BOOL"},
                    {"B", "BYTE"},     {"C", "CHAR"},     {"I", "INT"},   {"W", "WORD"},   {"D", "DWORD"},
                    {"R", "REAL"},     {"S", "STRING"}};

static s7_status nodes7_type(span code, const span *trailing, s7_tag *tag) {
    const char *name = NULL;
    for (size_t i = 0; i < sizeof nodes7_types / sizeof nodes7_types[0]; i++)
        if (eq(code, nodes7_types[i].code)) name = nodes7_types[i].name;
    if (name == NULL) return S7_ERR_MALFORMED;
    tag->count = 1;
    tag->bit = 0;
    if (strcmp(name, "BOOL") == 0) {
        if (trailing == NULL) return S7_ERR_MALFORMED;
        set_datatype_text(tag, "BOOL");
        return number(*trailing, &tag->bit);
    }
    if (strcmp(name, "STRING") == 0 || strcmp(name, "WSTRING") == 0) {
        if (trailing == NULL) return S7_ERR_MALFORMED;
        uint32_t length;
        S7_TRY(number(*trailing, &length));
        char datatype[S7_TAG_DATATYPE_MAX + 1];
        snprintf(datatype, sizeof datatype, "%s[%lu]", name, (unsigned long)length);
        set_datatype_text(tag, datatype);
        return S7_OK;
    }
    if (trailing != NULL) return S7_ERR_MALFORMED;
    set_datatype_text(tag, name);
    return S7_OK;
}

/* `OFFSET` or `OFFSET.SUFFIX`, both nonempty digits. */
static bool offset_and_suffix(span s, span *offset, span *suffix, bool *has_suffix) {
    span parts[2];
    size_t n = split_all(s, '.', parts, 2);
    if (n == 1) {
        *offset = parts[0];
        *has_suffix = false;
        return parts[0].n > 0 && all_digits(parts[0]);
    }
    if (n != 2) return false;
    *offset = parts[0];
    *suffix = parts[1];
    *has_suffix = true;
    return parts[0].n > 0 && all_digits(parts[0]) && parts[1].n > 0 && all_digits(parts[1]);
}

static size_t upper_prefix(span s) {
    size_t k = 0;
    while (k < s.n && is_upper(s.p[k])) k++;
    return k;
}

static s7_status nodes7_area_form(span s, s7_tag *tag) {
    if (s.n == 0) return S7_ERR_MALFORMED;
    switch (s.p[0]) {
    case 'M': tag->area = S7_AREA_MK; break;
    case 'I':
    case 'E': tag->area = S7_AREA_PE; break;
    case 'Q':
    case 'A': tag->area = S7_AREA_PA; break;
    default: return S7_ERR_MALFORMED;
    }
    span tail = drop(s, 1), offset, suffix;
    size_t k = upper_prefix(tail);
    bool has_suffix;
    if (!offset_and_suffix(drop(tail, k), &offset, &suffix, &has_suffix)) return S7_ERR_MALFORMED;
    tag->db = 0;
    if (k == 0) {
        if (!has_suffix) return S7_ERR_MALFORMED;
        set_datatype_text(tag, "BOOL");
        tag->count = 1;
        S7_TRY(number(offset, &tag->offset));
        S7_TRY(number(suffix, &tag->bit));
        return checked(tag);
    }
    S7_TRY(nodes7_type(mk(tail.p, k), has_suffix ? &suffix : NULL, tag));
    S7_TRY(number(offset, &tag->offset));
    return checked(tag);
}

static s7_status nodes7_upper(span s, s7_tag *tag) {
    if (s.n > 0 && s.p[0] == '%') s = drop(s, 1);
    span rest = drop(s, 2), db, tail;
    if (starts(s, "DB") && split_first(rest, ',', &db, &tail)) {
        size_t k = upper_prefix(tail);
        if (db.n == 0 || !all_digits(db) || k == 0) return S7_ERR_MALFORMED;
        span offset, suffix;
        bool has_suffix;
        if (!offset_and_suffix(drop(tail, k), &offset, &suffix, &has_suffix)) return S7_ERR_MALFORMED;
        tag->area = S7_AREA_DB;
        S7_TRY(nodes7_type(mk(tail.p, k), has_suffix ? &suffix : NULL, tag));
        S7_TRY(number(db, &tag->db));
        S7_TRY(number(offset, &tag->offset));
        return checked(tag);
    }
    return nodes7_area_form(s, tag);
}

s7_status s7_parse_nodes7(const char *text, size_t length, s7_tag *tag) {
    return with_upper(text, length, tag, nodes7_upper);
}

s7_status s7_parse_tag(const char *text, size_t length, bool strict, s7_tag *tag, s7_tag_dialect *dialect) {
    if (text == NULL && length > 0) return S7_ERR_ARGUMENT;
    span t = strip(mk(text, length));
    s7_tag_dialect which;
    s7_status status;
    if (has(t, ',')) {
        which = S7_TAG_NODES7;
        status = s7_parse_nodes7(t.p, t.n, tag);
    } else if (has(t, ':')) {
        which = S7_TAG_PLC4X;
        status = s7_parse_plc4x(t.p, t.n, tag);
    } else if (strict) {
        return S7_ERR_MALFORMED;
    } else {
        which = S7_TAG_NODES7;
        status = s7_parse_nodes7(t.p, t.n, tag);
    }
    if (status != S7_OK) return status;
    size_t size;
    if (strict && s7_tag_size(tag, &size) != S7_OK) return S7_ERR_MALFORMED;
    if (dialect != NULL) *dialect = which;
    return S7_OK;
}

/* --- rendering ---------------------------------------------------------------------------- */

static const char *area_prefix(s7_area area) {
    switch (area) {
    case S7_AREA_DB: return "DB";
    case S7_AREA_MK: return "M";
    case S7_AREA_PE: return "I";
    case S7_AREA_PA: return "Q";
    default: return "?";
    }
}

static s7_status finish(int written, size_t capacity) {
    if (written < 0) return S7_ERR_ARGUMENT;
    return (size_t)written < capacity ? S7_OK : S7_ERR_RANGE;
}

/* Append to a bounded output; `*used` counts what would have been written. */
static void put(char *out, size_t capacity, size_t *used, const char *data, size_t n) {
    for (size_t i = 0; i < n; i++, (*used)++)
        if (*used + 1 < capacity) out[*used] = data[i];
}

static void putf(char *out, size_t capacity, size_t *used, unsigned long value) {
    char digits[24];
    int n = snprintf(digits, sizeof digits, "%lu", value);
    put(out, capacity, used, digits, (size_t)n);
}

static void puts_(char *out, size_t capacity, size_t *used, const char *s) { put(out, capacity, used, s, strlen(s)); }

/* The number of elements of an array, as `[5]`. */
static void put_count(char *out, size_t capacity, size_t *used, const s7_tag *tag) {
    if (tag->count <= 1) return;
    puts_(out, capacity, used, "[");
    putf(out, capacity, used, tag->count);
    puts_(out, capacity, used, "]");
}

s7_status s7_render_plc4x(const s7_tag *tag, char *out, size_t capacity, size_t *length_out) {
    if (capacity == 0) return S7_ERR_RANGE;
    size_t used = 0;
    span type = dt(tag);
    uint32_t length;
    if (tag->area == S7_AREA_DB) {
        puts_(out, capacity, &used, "DB");
        putf(out, capacity, &used, tag->db);
        if (is_bool(tag)) {
            puts_(out, capacity, &used, ".DBX");
            putf(out, capacity, &used, tag->offset);
            puts_(out, capacity, &used, ".");
            putf(out, capacity, &used, tag->bit);
            puts_(out, capacity, &used, ":BOOL");
            put_count(out, capacity, &used, tag);
            goto done;
        }
        puts_(out, capacity, &used, ":");
    } else {
        puts_(out, capacity, &used, area_prefix(tag->area));
    }
    putf(out, capacity, &used, tag->offset);
    if (is_bool(tag)) {
        puts_(out, capacity, &used, ".");
        putf(out, capacity, &used, tag->bit);
        puts_(out, capacity, &used, ":BOOL");
        put_count(out, capacity, &used, tag);
        goto done;
    }
    puts_(out, capacity, &used, ":");
    put(out, capacity, &used, type.p, type.n);
    if (text_type(type, &length) == TEXT_NONE) put_count(out, capacity, &used, tag);
done:
    out[used < capacity ? used : capacity - 1] = '\0';
    if (length_out != NULL) *length_out = used;
    return used < capacity ? S7_OK : S7_ERR_RANGE;
}

static const struct {
    const char *name;
    const char *code;
} nodes7_codes[] = {{"BYTE", "B"},   {"CHAR", "C"}, {"SINT", "SINT"}, {"USINT", "USINT"}, {"INT", "I"},
                    {"WORD", "W"},   {"DINT", "DI"}, {"DWORD", "DW"},  {"REAL", "R"},     {"LREAL", "LR"},
                    {"LINT", "LI"},  {"ULINT", "ULI"}, {"LWORD", "LW"}};

static const char *nodes7_code(span datatype) {
    for (size_t i = 0; i < sizeof nodes7_codes / sizeof nodes7_codes[0]; i++)
        if (eq(datatype, nodes7_codes[i].name)) return nodes7_codes[i].code;
    return NULL;
}

static bool nodes7_nameable(const s7_tag *tag) {
    if (tag->count != 1 || (tag->area != S7_AREA_DB && tag->db != 0)) return false;
    if (is_bool(tag)) return tag->bit <= 7;
    if (tag->bit != 0) return false;
    if (nodes7_code(dt(tag)) != NULL) return true;
    uint32_t length;
    text_kind kind = text_type(dt(tag), &length);
    if (kind != TEXT_STRING && kind != TEXT_WSTRING) return false;
    char canonical[S7_TAG_DATATYPE_MAX + 16];
    snprintf(canonical, sizeof canonical, "%s[%lu]", kind == TEXT_STRING ? "STRING" : "WSTRING",
             (unsigned long)length);
    return eq(dt(tag), canonical);
}

s7_status s7_render_nodes7(const s7_tag *tag, char *out, size_t capacity) {
    if (!nodes7_nameable(tag)) return S7_ERR_UNSUPPORTED;
    char body[S7_TAG_DATATYPE_MAX + 48];
    uint32_t length;
    text_kind kind = text_type(dt(tag), &length);
    if (is_bool(tag)) {
        snprintf(body, sizeof body, "%s%lu.%lu", tag->area == S7_AREA_DB ? "X" : "", (unsigned long)tag->offset,
                 (unsigned long)tag->bit);
    } else if (kind != TEXT_NONE) {
        snprintf(body, sizeof body, "%s%lu.%lu", kind == TEXT_STRING ? "S" : "WS", (unsigned long)tag->offset,
                 (unsigned long)length);
    } else {
        snprintf(body, sizeof body, "%s%lu", nodes7_code(dt(tag)), (unsigned long)tag->offset);
    }
    int n = tag->area == S7_AREA_DB ? snprintf(out, capacity, "DB%lu,%s", (unsigned long)tag->db, body)
                                    : snprintf(out, capacity, "%s%s", area_prefix(tag->area), body);
    return finish(n, capacity);
}

/* --- values --------------------------------------------------------------------------------- */

typedef enum codec_kind {
    C_UNSIGNED,
    C_SIGNED,
    C_FLOAT,
    C_S5TIME,
    C_DT,
    C_DTL,
    C_STRING,
    C_FSTRING,
    C_WSTRING
} codec_kind;

typedef struct codec {
    codec_kind kind;
    size_t width;
    uint64_t max;       /* C_UNSIGNED: the largest value */
    bool wchar;         /* C_UNSIGNED: no surrogates */
    uint32_t length;    /* the string kinds: the declared length */
} codec;

static const struct {
    const char *name;
    codec_kind kind;
    unsigned width;
    uint64_t max;
} codecs[] = {{"BYTE", C_UNSIGNED, 1, 0xff},
              {"SINT", C_SIGNED, 1, 0},
              {"USINT", C_UNSIGNED, 1, 0xff},
              {"CHAR", C_UNSIGNED, 1, 0xff},
              {"INT", C_SIGNED, 2, 0},
              {"UINT", C_UNSIGNED, 2, 0xffff},
              {"WORD", C_UNSIGNED, 2, 0xffff},
              {"WCHAR", C_UNSIGNED, 2, 0xffff},
              {"DATE", C_UNSIGNED, 2, 65378},
              {"S5TIME", C_S5TIME, 2, 0},
              {"DINT", C_SIGNED, 4, 0},
              {"UDINT", C_UNSIGNED, 4, 0xffffffffu},
              {"DWORD", C_UNSIGNED, 4, 0xffffffffu},
              {"REAL", C_FLOAT, 4, 0xffffffffu},
              {"TIME", C_SIGNED, 4, 0},
              {"TOD", C_UNSIGNED, 4, 86399999u},
              {"LINT", C_SIGNED, 8, 0},
              {"ULINT", C_UNSIGNED, 8, UINT64_MAX},
              {"LWORD", C_UNSIGNED, 8, UINT64_MAX},
              {"LREAL", C_FLOAT, 8, UINT64_MAX},
              {"LTIME", C_SIGNED, 8, 0},
              {"LTOD", C_UNSIGNED, 8, 86399999999999u},
              {"LDT", C_UNSIGNED, 8, 9223372036854775807u},
              {"DT", C_DT, 8, 0},
              {"DTL", C_DTL, 12, 0}};

/* The element codec of a datatype; false for BOOL (bits) and unknown types. */
static bool codec_of(span datatype, codec *c) {
    memset(c, 0, sizeof *c);
    uint32_t length;
    switch (text_type(datatype, &length)) {
    case TEXT_FSTRING:
        c->kind = C_FSTRING;
        c->width = length;
        c->length = length;
        return true;
    case TEXT_STRING:
        c->kind = C_STRING;
        c->width = 2 + (size_t)length;
        c->length = length;
        return true;
    case TEXT_WSTRING:
        c->kind = C_WSTRING;
        c->width = 4 + 2 * (size_t)length;
        c->length = length;
        return true;
    default: break;
    }
    for (size_t i = 0; i < sizeof codecs / sizeof codecs[0]; i++) {
        if (eq(datatype, codecs[i].name)) {
            c->kind = codecs[i].kind;
            c->width = codecs[i].width;
            c->max = codecs[i].max;
            c->wchar = eq(datatype, "WCHAR");
            return true;
        }
    }
    return false;
}

static uint64_t be_value(const uint8_t *d, size_t k) {
    uint64_t v = 0;
    for (size_t i = 0; i < k; i++) v = v << 8 | d[i];
    return v;
}

static void be_put(uint8_t *out, size_t k, uint64_t v) {
    for (size_t i = k; i-- > 0;) {
        out[i] = (uint8_t)v;
        v >>= 8;
    }
}

static bool surrogate(uint64_t u) { return u >= 0xd800 && u <= 0xdfff; }

static s7_status decode_element(const codec *c, const uint8_t *d, s7_value *v) {
    memset(v, 0, sizeof *v);
    switch (c->kind) {
    case C_UNSIGNED:
        v->kind = S7_VALUE_UNSIGNED;
        v->u = be_value(d, c->width);
        if (v->u > c->max || (c->wchar && surrogate(v->u))) return S7_ERR_MALFORMED;
        return S7_OK;
    case C_FLOAT:
        v->kind = S7_VALUE_FLOAT;
        v->u = be_value(d, c->width);
        if (c->width == 4) {
            float f;
            uint32_t bits = (uint32_t)v->u;
            memcpy(&f, &bits, 4);
            v->f = (double)f;
        } else {
            memcpy(&v->f, &v->u, 8);
        }
        return S7_OK;
    case C_SIGNED: {
        v->kind = S7_VALUE_SIGNED;
        uint64_t u = be_value(d, c->width);
        if (c->width < 8 && (u >> (8 * c->width - 1)) != 0) u |= ~(uint64_t)0 << (8 * c->width);
        v->i = (int64_t)u;
        return S7_OK;
    }
    case C_S5TIME: {
        uint32_t ms;
        v->kind = S7_VALUE_UNSIGNED;
        S7_TRY(s7_decode_s5time(d, 2, &ms));
        v->u = ms;
        return S7_OK;
    }
    case C_DT: v->kind = S7_VALUE_DT; return s7_decode_dt(d, 8, &v->dt);
    case C_DTL: v->kind = S7_VALUE_DTL; return s7_decode_dtl(d, 12, &v->dtl);
    case C_STRING: {
        v->kind = S7_VALUE_CHARS;
        unsigned max = d[0], length = d[1];
        if (c->length > 254 || length > max || max > 254 || length > c->length) return S7_ERR_MALFORMED;
        v->chars = malloc(length + 1u);
        if (v->chars == NULL) return S7_ERR_NO_MEMORY;
        memcpy(v->chars, d + 2, length);
        v->length = length;
        return S7_OK;
    }
    case C_FSTRING: {
        v->kind = S7_VALUE_CHARS;
        size_t length = c->length;
        while (length > 0 && d[length - 1] == 0x20) length--;
        v->chars = malloc(length + 1);
        if (v->chars == NULL) return S7_ERR_NO_MEMORY;
        memcpy(v->chars, d, length);
        v->length = length;
        return S7_OK;
    }
    case C_WSTRING: {
        v->kind = S7_VALUE_WCHARS;
        unsigned max = s7_get_u16(d), length = s7_get_u16(d + 2);
        if (c->length > 16382 || length > max || max > 16382 || length > c->length) return S7_ERR_MALFORMED;
        v->units = malloc(sizeof *v->units * (length + 1u));
        if (v->units == NULL) return S7_ERR_NO_MEMORY;
        for (unsigned i = 0; i < length; i++) {
            v->units[i] = s7_get_u16(d + 4 + 2 * i);
            if (surrogate(v->units[i])) return S7_ERR_MALFORMED;
        }
        v->length = length;
        return S7_OK;
    }
    }
    return S7_ERR_UNSUPPORTED;
}

s7_status s7_decode_tag(const s7_tag *tag, const uint8_t *data, size_t size, s7_value **values, size_t *count) {
    *values = NULL;
    *count = 0;
    if (data == NULL && size > 0) return S7_ERR_ARGUMENT;
    codec c;
    if (is_bool(tag)) {
        if (((uint64_t)tag->bit + tag->count + 7) / 8 != size) return S7_ERR_MALFORMED;
    } else if (!codec_of(dt(tag), &c)) {
        return S7_ERR_UNSUPPORTED;
    } else if ((uint64_t)c.width * tag->count != size) {
        return S7_ERR_MALFORMED;
    }
    s7_value *out = calloc((size_t)tag->count + 1, sizeof *out);
    if (out == NULL) return S7_ERR_NO_MEMORY;
    s7_status status = S7_OK;
    if (is_bool(tag)) {
        for (uint32_t i = 0; status == S7_OK && i < tag->count; i++) {
            uint64_t p = (uint64_t)tag->bit + i;
            out[i].kind = S7_VALUE_BOOL;
            out[i].b = (data[p / 8] >> (p % 8)) & 1;
        }
    } else {
        for (uint32_t i = 0; status == S7_OK && i < tag->count; i++)
            status = decode_element(&c, data + (size_t)i * c.width, &out[i]);
    }
    if (status != S7_OK) {
        s7_values_free(out, tag->count);
        return status;
    }
    *values = out;
    *count = tag->count;
    return S7_OK;
}

static s7_status encode_element(const codec *c, const s7_value *v, s7_buf *buf) {
    uint8_t bytes[12];
    switch (c->kind) {
    case C_UNSIGNED:
        if (v->kind != S7_VALUE_UNSIGNED || v->u > c->max || (c->wchar && surrogate(v->u))) return S7_ERR_RANGE;
        be_put(bytes, c->width, v->u);
        break;
    case C_FLOAT:
        if (v->kind == S7_VALUE_UNSIGNED) {
            if (v->u > c->max) return S7_ERR_RANGE;
            be_put(bytes, c->width, v->u);
        } else if (v->kind == S7_VALUE_FLOAT) {
            if (c->width == 4) {
                float f = (float)v->f;
                uint32_t bits;
                memcpy(&bits, &f, 4);
                be_put(bytes, 4, bits);
            } else {
                uint64_t bits;
                memcpy(&bits, &v->f, 8);
                be_put(bytes, 8, bits);
            }
        } else {
            return S7_ERR_RANGE;
        }
        break;
    case C_SIGNED: {
        if (v->kind != S7_VALUE_SIGNED) return S7_ERR_RANGE;
        if (c->width < 8) {
            int64_t limit = (int64_t)1 << (8 * c->width - 1);
            if (v->i < -limit || v->i >= limit) return S7_ERR_RANGE;
        }
        be_put(bytes, c->width, (uint64_t)v->i);
        break;
    }
    case C_S5TIME: {
        uint32_t back;
        if (v->kind != S7_VALUE_UNSIGNED || v->u > UINT32_MAX) return S7_ERR_RANGE;
        s7_encode_s5time((uint32_t)v->u, bytes);
        if (s7_decode_s5time(bytes, 2, &back) != S7_OK || back != v->u) return S7_ERR_RANGE;
        break;
    }
    case C_DT:
        if (v->kind != S7_VALUE_DT) return S7_ERR_RANGE;
        S7_TRY(s7_encode_dt(&v->dt, bytes));
        break;
    case C_DTL:
        if (v->kind != S7_VALUE_DTL) return S7_ERR_RANGE;
        S7_TRY(s7_encode_dtl(&v->dtl, bytes));
        break;
    case C_STRING:
        if (v->kind != S7_VALUE_CHARS || v->length > c->length || c->length > 254) return S7_ERR_RANGE;
        s7_buf_u8(buf, (uint8_t)c->length);
        s7_buf_u8(buf, (uint8_t)v->length);
        s7_buf_append(buf, v->chars, v->length);
        for (size_t i = v->length; i < c->length; i++) s7_buf_u8(buf, 0x20);
        return S7_OK;
    case C_FSTRING:
        if (v->kind != S7_VALUE_CHARS || v->length > c->length) return S7_ERR_RANGE;
        if (v->length > 0 && v->chars[v->length - 1] == 0x20) return S7_ERR_RANGE;
        s7_buf_append(buf, v->chars, v->length);
        for (size_t i = v->length; i < c->length; i++) s7_buf_u8(buf, 0x20);
        return S7_OK;
    case C_WSTRING:
        if (v->kind != S7_VALUE_WCHARS || v->length > c->length || c->length > 16382) return S7_ERR_RANGE;
        for (size_t i = 0; i < v->length; i++)
            if (surrogate(v->units[i])) return S7_ERR_RANGE;
        s7_buf_u16(buf, (uint16_t)c->length);
        s7_buf_u16(buf, (uint16_t)v->length);
        for (size_t i = 0; i < v->length; i++) s7_buf_u16(buf, v->units[i]);
        for (size_t i = v->length; i < c->length; i++) s7_buf_u16(buf, 0);
        return S7_OK;
    }
    s7_buf_append(buf, bytes, c->width);
    return S7_OK;
}

s7_status s7_encode_tag(const s7_tag *tag, const uint8_t *current, size_t current_size, const s7_value *values,
                        size_t count, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (count != tag->count || (values == NULL && count > 0)) return S7_ERR_ARGUMENT;
    s7_buf buf;
    s7_buf_init(&buf);
    if (is_bool(tag)) {
        size_t size = (size_t)(((uint64_t)tag->bit + tag->count + 7) / 8);
        if (current_size != size || (current == NULL && size > 0)) return S7_ERR_ARGUMENT;
        for (size_t i = 0; i < count; i++)
            if (values[i].kind != S7_VALUE_BOOL) return S7_ERR_RANGE;
        s7_buf_append(&buf, current, size);
        for (size_t i = 0; i < count && !buf.failed; i++) {
            uint64_t p = (uint64_t)tag->bit + i;
            uint8_t mask = (uint8_t)(1u << (p % 8));
            if (values[i].b) buf.data[p / 8] |= mask;
            else buf.data[p / 8] &= (uint8_t)~mask;
        }
        return s7_buf_take(&buf, out);
    }
    codec c;
    if (!codec_of(dt(tag), &c)) return S7_ERR_UNSUPPORTED;
    for (size_t i = 0; i < count; i++) {
        s7_status status = encode_element(&c, &values[i], &buf);
        if (status != S7_OK) {
            s7_buf_free(&buf);
            return status;
        }
    }
    return s7_buf_take(&buf, out);
}
