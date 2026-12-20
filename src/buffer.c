#include "buffer.h"

#include <stdlib.h>
#include <string.h>

void s7_buf_init(s7_buf *buf) {
    buf->data = NULL;
    buf->size = 0;
    buf->capacity = 0;
    buf->failed = 0;
}

void s7_buf_free(s7_buf *buf) {
    free(buf->data);
    s7_buf_init(buf);
}

void s7_buf_clear(s7_buf *buf) {
    buf->size = 0;
    buf->failed = 0;
}

int s7_buf_reserve(s7_buf *buf, size_t extra) {
    if (buf->failed) return 0;
    if (extra > SIZE_MAX - buf->size) {
        buf->failed = 1;
        return 0;
    }
    size_t needed = buf->size + extra;
    if (needed <= buf->capacity) return 1;
    size_t capacity = buf->capacity ? buf->capacity : 64;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    uint8_t *grown = realloc(buf->data, capacity);
    if (grown == NULL) {
        buf->failed = 1;
        return 0;
    }
    buf->data = grown;
    buf->capacity = capacity;
    return 1;
}

void s7_buf_append(s7_buf *buf, const void *data, size_t size) {
    if (size == 0 || !s7_buf_reserve(buf, size)) return;
    memcpy(buf->data + buf->size, data, size);
    buf->size += size;
}

void s7_buf_u8(s7_buf *buf, uint8_t value) { s7_buf_append(buf, &value, 1); }

void s7_buf_u16(s7_buf *buf, uint16_t value) {
    uint8_t bytes[2];
    s7_put_u16(bytes, value);
    s7_buf_append(buf, bytes, 2);
}

void s7_buf_u24(s7_buf *buf, uint32_t value) {
    uint8_t bytes[3] = {(uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value};
    s7_buf_append(buf, bytes, 3);
}

void s7_buf_u32(s7_buf *buf, uint32_t value) {
    uint8_t bytes[4];
    s7_put_u32(bytes, value);
    s7_buf_append(buf, bytes, 4);
}

void s7_buf_str(s7_buf *buf, const char *text) { s7_buf_append(buf, text, strlen(text)); }

void s7_buf_consume(s7_buf *buf, size_t count) {
    if (count >= buf->size) {
        buf->size = 0;
        return;
    }
    memmove(buf->data, buf->data + count, buf->size - count);
    buf->size -= count;
}

s7_status s7_buf_take(s7_buf *buf, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (buf->failed) {
        s7_buf_free(buf);
        return S7_ERR_NO_MEMORY;
    }
    if (buf->size == 0) {
        s7_buf_free(buf);
        return S7_OK;
    }
    out->data = buf->data;
    out->size = buf->size;
    s7_buf_init(buf);
    return S7_OK;
}

s7_status s7_read_u8(s7_reader *reader, uint8_t *value) {
    if (s7_reader_left(reader) < 1) return S7_ERR_TRUNCATED;
    *value = reader->data[reader->offset++];
    return S7_OK;
}

s7_status s7_read_u16(s7_reader *reader, uint16_t *value) {
    if (s7_reader_left(reader) < 2) return S7_ERR_TRUNCATED;
    *value = s7_get_u16(reader->data + reader->offset);
    reader->offset += 2;
    return S7_OK;
}

s7_status s7_read_u32(s7_reader *reader, uint32_t *value) {
    if (s7_reader_left(reader) < 4) return S7_ERR_TRUNCATED;
    *value = s7_get_u32(reader->data + reader->offset);
    reader->offset += 4;
    return S7_OK;
}

s7_status s7_read_bytes(s7_reader *reader, size_t count, const uint8_t **bytes) {
    if (s7_reader_left(reader) < count) return S7_ERR_TRUNCATED;
    *bytes = reader->data + reader->offset;
    reader->offset += count;
    return S7_OK;
}
