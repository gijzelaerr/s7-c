/* Helpers of the oracle files: a growable answer text, hex and number parsing. */
#ifndef S7_ORACLE_TEXT_H
#define S7_ORACLE_TEXT_H

#include <stddef.h>
#include <stdint.h>

typedef struct text {
    char *data;
    size_t size;
    size_t capacity;
} text;

typedef struct bytes {
    uint8_t *data;
    size_t size;
} bytes;

void text_init(text *t);
void text_add(text *t, const char *s);
void text_addf(text *t, const char *format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
void text_hex(text *t, const uint8_t *data, size_t size);
void text_hex_or_dash(text *t, const uint8_t *data, size_t size);
char *text_take(text *t);

int parse_hex(const char *s, bytes *out);
void bytes_free(bytes *b);
int parse_nat(const char *s, uint64_t *value);
int parse_int(const char *s, int64_t *value);
size_t split_words(char *line, char **words, size_t max);
size_t split_on(char *s, char sep, char **parts, size_t max);

/* The kinds of oracle_more.c: an answer, or NULL when `w[0]` is none of them. */
char *run_kind(char **w, size_t n);
/* The PPI kinds of oracle_ppi.c. */
char *run_ppi_kind(char **w, size_t n);
/* `enc routedcr ...` */
char *run_routed(char **w, size_t n);

#endif
