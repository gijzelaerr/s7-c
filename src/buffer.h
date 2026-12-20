/* Internal: a growable byte buffer for encoding and a bounded reader for decoding. */
#ifndef S7_BUFFER_H
#define S7_BUFFER_H

#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

/* An append-only buffer. An allocation failure sets `failed`; later appends do nothing, so
 * a builder checks once at the end. */
typedef struct s7_buf {
    uint8_t *data;
    size_t size;
    size_t capacity;
    int failed;
} s7_buf;

void s7_buf_init(s7_buf *buf);
void s7_buf_free(s7_buf *buf);
void s7_buf_clear(s7_buf *buf);
int s7_buf_reserve(s7_buf *buf, size_t extra);
void s7_buf_append(s7_buf *buf, const void *data, size_t size);
void s7_buf_u8(s7_buf *buf, uint8_t value);
void s7_buf_u16(s7_buf *buf, uint16_t value);
void s7_buf_u24(s7_buf *buf, uint32_t value);
void s7_buf_u32(s7_buf *buf, uint32_t value);
void s7_buf_str(s7_buf *buf, const char *text);
/* Remove the first `count` bytes. */
void s7_buf_consume(s7_buf *buf, size_t count);
/* Hand the bytes over as a s7_bytes result (NULL data for an empty buffer); NO_MEMORY when
 * an append failed. The buffer is reset either way. */
s7_status s7_buf_take(s7_buf *buf, s7_bytes *out);

/* A reader over data[0..size). Every read checks the bounds and leaves the position
 * unchanged on failure. */
typedef struct s7_reader {
    const uint8_t *data;
    size_t size;
    size_t offset;
} s7_reader;

static inline s7_reader s7_reader_make(const uint8_t *data, size_t size) {
    static const uint8_t empty[1] = {0};
    s7_reader reader = {data != NULL ? data : empty, data != NULL ? size : 0, 0};
    return reader;
}
static inline size_t s7_reader_left(const s7_reader *reader) { return reader->size - reader->offset; }

s7_status s7_read_u8(s7_reader *reader, uint8_t *value);
s7_status s7_read_u16(s7_reader *reader, uint16_t *value);
s7_status s7_read_u32(s7_reader *reader, uint32_t *value);
s7_status s7_read_bytes(s7_reader *reader, size_t count, const uint8_t **bytes);
static inline s7_status s7_read_finish(const s7_reader *reader) {
    return reader->offset == reader->size ? S7_OK : S7_ERR_MALFORMED;
}

static inline uint16_t s7_get_u16(const uint8_t *p) { return (uint16_t)((unsigned)p[0] << 8 | p[1]); }
static inline uint32_t s7_get_u32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint64_t s7_get_u64(const uint8_t *p) { return (uint64_t)s7_get_u32(p) << 32 | s7_get_u32(p + 4); }
static inline void s7_put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static inline void s7_put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static inline void s7_put_u64(uint8_t *p, uint64_t v) {
    s7_put_u32(p, (uint32_t)(v >> 32));
    s7_put_u32(p + 4, (uint32_t)v);
}

#define S7_TRY(expr)                                        \
    do {                                                    \
        s7_status s7_try_status_ = (expr);                  \
        if (s7_try_status_ != S7_OK) return s7_try_status_; \
    } while (0)

#endif
