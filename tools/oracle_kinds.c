/* The s7-lean decoder oracle protocol (DecodeMain.lean) on the s7-c codecs: one request line
 * in, one answer line out. Integer arguments narrow to their field as the Lean oracle's
 * UInt*.ofNat does. */
#include "oracle_kinds.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "oracle_text.h"
#include "s7/protocol.h"

/* --- helpers shared with the other oracle files (oracle_text.h) --------------------------- */

void text_init(text *t) {
    t->data = NULL;
    t->size = 0;
    t->capacity = 0;
}

static void text_reserve(text *t, size_t extra) {
    if (t->size + extra + 1 <= t->capacity) return;
    size_t capacity = t->capacity ? t->capacity : 128;
    while (capacity < t->size + extra + 1) capacity *= 2;
    char *grown = realloc(t->data, capacity);
    if (grown == NULL) abort();
    t->data = grown;
    t->capacity = capacity;
}

void text_add(text *t, const char *s) {
    size_t n = strlen(s);
    text_reserve(t, n);
    memcpy(t->data + t->size, s, n + 1);
    t->size += n;
}

void text_addf(text *t, const char *format, ...) {
    va_list args;
    va_start(args, format);
    va_list copy;
    va_copy(copy, args);
    int n = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (n < 0) abort();
    text_reserve(t, (size_t)n);
    vsnprintf(t->data + t->size, (size_t)n + 1, format, args);
    t->size += (size_t)n;
    va_end(args);
}

void text_hex(text *t, const uint8_t *data, size_t size) {
    text_reserve(t, 2 * size);
    for (size_t i = 0; i < size; i++) text_addf(t, "%02x", data[i]);
}

void text_hex_or_dash(text *t, const uint8_t *data, size_t size) {
    if (size == 0) text_add(t, "-");
    else text_hex(t, data, size);
}

void text_field(text *t) { text_add(t, " "); }

char *text_take(text *t) {
    if (t->data == NULL) text_add(t, "");
    return t->data;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int parse_hex(const char *s, bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (strcmp(s, "-") == 0) return 1;
    size_t n = strlen(s);
    if (n % 2 != 0) return 0;
    out->data = malloc(n / 2 + 1);
    if (out->data == NULL) abort();
    for (size_t i = 0; i < n / 2; i++) {
        int high = hex_value(s[2 * i]), low = hex_value(s[2 * i + 1]);
        if (high < 0 || low < 0) {
            free(out->data);
            out->data = NULL;
            return 0;
        }
        out->data[i] = (uint8_t)(high * 16 + low);
    }
    out->size = n / 2;
    return 1;
}

void bytes_free(bytes *b) {
    free(b->data);
    b->data = NULL;
    b->size = 0;
}

/* Lean's String.toNat?: decimal digits (and `_` between them), at least one digit. Values
 * beyond 64 bits saturate, which no corpus argument reaches. */
int parse_nat(const char *s, uint64_t *value) {
    if (*s == '\0' || *s == '_') return 0;
    uint64_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '_') {
            if (p[1] == '\0' || p[1] == '_') return 0;
            continue;
        }
        if (*p < '0' || *p > '9') return 0;
        unsigned digit = (unsigned)(*p - '0');
        v = v > (UINT64_MAX - digit) / 10 ? UINT64_MAX : v * 10 + digit;
    }
    *value = v;
    return 1;
}

/* Lean's String.toInt?: an optional `-` (or `+`) and a natural number. */
int parse_int(const char *s, int64_t *value) {
    int negative = 0;
    if (*s == '-' || *s == '+') {
        negative = *s == '-';
        s++;
    }
    uint64_t magnitude;
    if (!parse_nat(s, &magnitude)) return 0;
    if (magnitude > (uint64_t)INT64_MAX) magnitude = (uint64_t)INT64_MAX;
    *value = negative ? -(int64_t)magnitude : (int64_t)magnitude;
    return 1;
}

size_t split_words(char *line, char **words, size_t max) {
    size_t count = 0;
    char *p = line;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (count == max) return max + 1;
        words[count++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = '\0';
    }
    return count;
}

size_t split_on(char *s, char sep, char **parts, size_t max) {
    size_t count = 0;
    char *p = s;
    for (;;) {
        if (count == max) return max + 1;
        parts[count++] = p;
        char *next = strchr(p, sep);
        if (next == NULL) break;
        *next = '\0';
        p = next + 1;
    }
    return count;
}

/* --- S7 PDU kinds ----------------------------------------------------------------------------- */

static char *reject(void) {
    char *s = malloc(7);
    if (s == NULL) abort();
    memcpy(s, "reject", 7);
    return s;
}

static char *accept_bytes(s7_status status, s7_bytes *pdu) {
    if (status != S7_OK) return reject();
    text t;
    text_init(&t);
    text_add(&t, "accept ");
    text_hex(&t, pdu->data, pdu->size);
    s7_bytes_free(pdu);
    return text_take(&t);
}

static char *run_encode(char **w, size_t n) {
    uint64_t a[6] = {0};
    s7_bytes pdu = {NULL, 0};
    const char *verb = w[0];
    /* Every numeric argument after the verb, except dlfrag's payload. */
    size_t numeric = strcmp(verb, "dlfrag") == 0 ? 2 : n - 1;
    for (size_t i = 0; i < numeric && i < 6; i++)
        if (!parse_nat(w[1 + i], &a[i])) return reject();
    uint16_t r = (uint16_t)a[0];
#define NARGS(k) \
    if (n != (k) + 1) return reject()
    if (strcmp(verb, "readclock") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_read_clock(r, &pdu), &pdu);
    }
    if (strcmp(verb, "listblocks") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_list_blocks(r, &pdu), &pdu);
    }
    if (strcmp(verb, "listblocksoftype") == 0) {
        NARGS(2);
        return accept_bytes(s7_encode_list_blocks_of_type(r, (uint8_t)a[1], &pdu), &pdu);
    }
    if (strcmp(verb, "blockinfo") == 0) {
        NARGS(3);
        if (!s7_block_type_valid((uint8_t)a[1]) || a[2] > 99999) return reject();
        return accept_bytes(s7_encode_block_info(r, (uint8_t)a[1], (uint32_t)a[2], &pdu), &pdu);
    }
    if (strcmp(verb, "szl") == 0) {
        NARGS(3);
        return accept_bytes(s7_encode_read_szl(r, (uint16_t)a[1], (uint16_t)a[2], &pdu), &pdu);
    }
    if (strcmp(verb, "szlnext") == 0) {
        NARGS(2);
        return accept_bytes(s7_encode_read_szl_next(r, (uint8_t)a[1], &pdu), &pdu);
    }
    if (strcmp(verb, "download") == 0) {
        NARGS(5);
        if (!s7_block_type_valid((uint8_t)a[1]) || a[2] > 99999 || a[3] > 999999 || a[4] > 999999) return reject();
        return accept_bytes(
            s7_encode_request_download(r, (uint8_t)a[1], (uint32_t)a[2], (uint32_t)a[3], (uint32_t)a[4], &pdu), &pdu);
    }
    if (strcmp(verb, "dlfrag") == 0) {
        NARGS(3);
        bytes payload;
        if (!parse_hex(w[3], &payload)) return reject();
        char *answer = accept_bytes(s7_encode_download_fragment(r, a[1] != 0, payload.data, payload.size, &pdu), &pdu);
        bytes_free(&payload);
        return answer;
    }
    if (strcmp(verb, "startupload") == 0) {
        NARGS(3);
        if (!s7_block_type_valid((uint8_t)a[1]) || a[2] > 99999) return reject();
        return accept_bytes(s7_encode_start_upload(r, (uint8_t)a[1], (uint32_t)a[2], &pdu), &pdu);
    }
    if (strcmp(verb, "upload") == 0) {
        NARGS(2);
        return accept_bytes(s7_encode_upload(r, (uint8_t)a[1], &pdu), &pdu);
    }
    if (strcmp(verb, "endupload") == 0) {
        NARGS(2);
        return accept_bytes(s7_encode_end_upload(r, (uint8_t)a[1], &pdu), &pdu);
    }
    if (strcmp(verb, "compress") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_compress(r, &pdu), &pdu);
    }
    if (strcmp(verb, "copyramrom") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_copy_ram_to_rom(r, &pdu), &pdu);
    }
    if (strcmp(verb, "plcstop") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_plc_stop(r, &pdu), &pdu);
    }
    if (strcmp(verb, "plchot") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_plc_hot_start(r, &pdu), &pdu);
    }
    if (strcmp(verb, "plccold") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_plc_cold_start(r, &pdu), &pdu);
    }
    if (strcmp(verb, "dlended") == 0) {
        NARGS(1);
        return accept_bytes(s7_encode_download_ended(r, &pdu), &pdu);
    }
    if (strcmp(verb, "insert") == 0) {
        NARGS(3);
        if (!s7_block_type_valid((uint8_t)a[1]) || a[2] > 99999) return reject();
        return accept_bytes(s7_encode_insert_block(r, (uint8_t)a[1], (uint32_t)a[2], &pdu), &pdu);
    }
    if (strcmp(verb, "dbread") == 0) {
        NARGS(4);
        if (a[2] > UINT32_MAX || a[3] > UINT32_MAX) return reject();
        return accept_bytes(s7_encode_db_read(r, (uint16_t)a[1], (uint32_t)a[2], (uint32_t)a[3], &pdu), &pdu);
    }
#undef NARGS
    return reject();
}

/* A response kind: decode the PDU, then the service check. */
static char *run_response(char **w, size_t n) {
    const char *kind = w[0];
    uint64_t r, f = 0;
    bytes pdu;
    s7_response response;
    char *answer = NULL;
    size_t hex_at = strcmp(kind, "ctrlresp") == 0 || strcmp(kind, "read") == 0 ? 3 : 2;
    if (n != hex_at + 1 || !parse_nat(w[1], &r) || (hex_at == 3 && !parse_nat(w[2], &f))) return reject();
    if (!parse_hex(w[hex_at], &pdu)) return reject();
    if (s7_decode_response(pdu.data, pdu.size, &response) != S7_OK) {
        bytes_free(&pdu);
        return reject();
    }
    text t;
    text_init(&t);
    if (strcmp(kind, "upload") == 0) {
        bool last;
        const uint8_t *data;
        size_t size;
        if (s7_decode_upload(&response, (uint16_t)r, &last, &data, &size) == S7_OK) {
            text_addf(&t, "accept %d ", last ? 1 : 0);
            text_hex(&t, data, size);
            answer = text_take(&t);
        }
    } else if (strcmp(kind, "read") == 0) {
        const uint8_t *data;
        if (s7_decode_read(&response, (uint16_t)r, S7_AREA_DB, (size_t)f, &data) == S7_OK) {
            text_add(&t, "accept ");
            text_hex(&t, data, (size_t)f);
            answer = text_take(&t);
        }
    } else if (strcmp(kind, "startupresp") == 0) {
        uint8_t id;
        bool has;
        uint32_t load;
        if (s7_decode_start_upload(&response, (uint16_t)r, &id, &has, &load) == S7_OK) {
            text_addf(&t, "accept %u ", id);
            if (has) text_addf(&t, "%" PRIu32, load);
            else text_add(&t, "-");
            answer = text_take(&t);
        }
    } else if (strcmp(kind, "endupresp") == 0) {
        if (s7_decode_end_upload(&response, (uint16_t)r) == S7_OK) {
            text_add(&t, "accept");
            answer = text_take(&t);
        }
    } else if (strcmp(kind, "ctrlresp") == 0) {
        if (s7_decode_plc_control(&response, (uint16_t)r, (uint8_t)f) == S7_OK) {
            text_add(&t, "accept");
            answer = text_take(&t);
        }
    }
    bytes_free(&pdu);
    if (answer == NULL) {
        free(t.data);
        return reject();
    }
    return answer;
}

static char *run_s7(char **w, size_t n) {
    const char *kind = w[0];
    text t;
    text_init(&t);
    bytes data;
    if (strcmp(kind, "enc") == 0) {
        if (n < 2) return reject();
        if (strcmp(w[1], "routedcr") == 0) return run_routed(w, n);
        return run_encode(w + 1, n - 1);
    }
    if (strcmp(kind, "upload") == 0 || strcmp(kind, "read") == 0 || strcmp(kind, "startupresp") == 0 ||
        strcmp(kind, "endupresp") == 0 || strcmp(kind, "ctrlresp") == 0)
        return run_response(w, n);
    if (strcmp(kind, "userdata") == 0) {
        uint64_t r, g, s;
        if (n != 5 || !parse_nat(w[1], &r) || !parse_nat(w[2], &g) || !parse_nat(w[3], &s) || !parse_hex(w[4], &data))
            return reject();
        s7_userdata_response response;
        s7_status status =
            s7_decode_userdata_response(data.data, data.size, (uint16_t)r, (uint8_t)g, (uint8_t)s, &response);
        if (status == S7_OK) {
            text_addf(&t, "accept %u %d ", response.sequence, response.more ? 1 : 0);
            text_hex(&t, response.payload, response.payload_size);
        }
        bytes_free(&data);
        return status == S7_OK ? text_take(&t) : reject();
    }
    if (strcmp(kind, "dlreq") == 0) {
        uint64_t f, ty, number;
        if (n != 5 || !parse_nat(w[1], &f) || !parse_nat(w[2], &ty) || !parse_nat(w[3], &number) ||
            !parse_hex(w[4], &data))
            return reject();
        s7_job job;
        int ok = s7_block_type_valid((uint8_t)ty) && s7_decode_job(data.data, data.size, &job) == S7_OK &&
                 number <= 99999 && s7_validate_download_service(&job, (uint8_t)f, (uint8_t)ty, (uint32_t)number) == S7_OK;
        bytes_free(&data);
        if (!ok) return reject();
        text_add(&t, "accept");
        return text_take(&t);
    }
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_status status = S7_ERR_ARGUMENT;
    if (strcmp(kind, "blockcounts") == 0) {
        s7_block_counts c;
        status = s7_decode_block_counts(data.data, data.size, &c);
        if (status == S7_OK) text_addf(&t, "accept %u %u %u %u %u %u %u", c.ob, c.fb, c.fc, c.sfb, c.sfc, c.db, c.sdb);
    } else if (strcmp(kind, "blocklist") == 0) {
        size_t count;
        status = s7_block_entry_count(data.size, &count);
        if (status == S7_OK) {
            s7_block_entry *entries = calloc(count + 1, sizeof *entries);
            if (entries == NULL) abort();
            status = s7_decode_block_entries(data.data, data.size, entries);
            text_add(&t, "accept");
            for (size_t i = 0; i < count; i++) text_addf(&t, " %u", entries[i].number);
            free(entries);
        }
    } else if (strcmp(kind, "blockinfo") == 0) {
        s7_block_info i;
        status = s7_decode_block_info(data.data, data.size, &i);
        if (status == S7_OK)
            text_addf(&t, "accept %u %u %" PRIu32 " %u %u %u %u %u %u", i.number, i.mc7_size, i.load_size,
                      i.local_data_size, i.sbb_size, i.checksum, i.version, i.flags, i.language);
    } else if (strcmp(kind, "clock") == 0) {
        s7_datetime d;
        status = s7_decode_plc_datetime(data.data, data.size, &d);
        if (status == S7_OK)
            text_addf(&t, "accept %d %d %d %d %d %d %d %d", d.year, d.month, d.day, d.hour, d.minute, d.second,
                      d.millisecond, d.weekday);
    }
    bytes_free(&data);
    if (status != S7_OK) {
        free(t.data);
        return reject();
    }
    return text_take(&t);
}

char *s7_oracle_answer(const char *line) {
    size_t length = strlen(line);
    char *copy = malloc(length + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, line, length + 1);
    while (length > 0 && (copy[length - 1] == '\n' || copy[length - 1] == '\r' || copy[length - 1] == ' ' ||
                          copy[length - 1] == '\t'))
        copy[--length] = '\0';
    char *words[16];
    size_t n = split_words(copy, words, 15);
    char *answer;
    if (n == 0 || n > 15) {
        answer = reject();
    } else {
        answer = run_kind(words, n);
        if (answer == NULL) answer = run_s7(words, n);
    }
    free(copy);
    return answer;
}
