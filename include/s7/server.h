/* The S7 server emulator's protocol core, as python-snap7's Server answers a client: registered memory
   areas, the CPU state, and per-connection sessions (ISO connection, upload and download), without I/O.
   s7/server_io.h runs it on TCP. */
#ifndef S7_SERVER_H
#define S7_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* CPU states (python-snap7's CPUState). */
#define S7_SERVER_CPU_UNKNOWN 0u
#define S7_SERVER_CPU_STOP 4u
#define S7_SERVER_CPU_RUN 8u

/* A registered area: the wire area code (0x84 DB, 0x81 inputs, 0x82 outputs, 0x83 markers, 0x1C counters,
   0x1D timers) and the DB number (the index for other areas). Client writes to a read-only area are refused. */
typedef struct {
    uint8_t code;
    uint32_t index;
    uint8_t *data;
    size_t size;
    bool read_only;
} s7_server_area;

/* One item a client read or wrote (or tried to): the wire area code, the DB number (0 for other areas), the first
   byte, the bit of a BIT item, the size in bytes, the word length and the item's return code (0xFF: success). */
typedef struct {
    bool write;
    uint8_t code;
    uint32_t index;
    uint32_t start;
    uint8_t bit;
    uint32_t size;
    uint8_t word_length;
    uint8_t result;
} s7_server_access;

/* Calls the core makes while it answers a read or write item; every member may be NULL.
   - before: just before an area is looked up for an item (the server's area locks wait here); false answers the
     item with "object does not exist" (0x0A) and leaves the area alone.
   - rw: when set, items are served by it instead of the registered areas (Snap7's Srv_SetRWAreaCallback):
     a read fills data[0..size) (for a BIT item, the whole byte at `start`; the core takes the bit), a write
     gets the bytes in data (for a BIT item, one byte holding 0 or 1). Return true when served; false answers
     the item with "object does not exist" (0x0A).
   - after: when an item has been answered (its access, with its return code). */
typedef struct {
    void *context;
    bool (*before)(void *context, uint8_t code, uint32_t index);
    bool (*rw)(void *context, const s7_server_access *access, uint8_t *data);
    void (*after)(void *context, const s7_server_access *access);
} s7_server_hooks;

/* What the server shares between its clients: the CPU state and the areas, in registration order, and the
   hooks (NULL: none). */
typedef struct {
    uint8_t cpu;
    s7_server_area *areas;
    size_t area_count;
    size_t area_capacity;
    const s7_server_hooks *hooks;
} s7_server_core;

/* The wall clock the server answers a clock read with. */
typedef struct {
    uint32_t year, month, day, hour, minute, second, millisecond;
    uint32_t weekday; /* 1 = Sunday ... 7 = Saturday */
} s7_server_clock;

void s7_server_core_init(s7_server_core *core, uint8_t cpu);
void s7_server_core_free(s7_server_core *core);
/* Register (or replace) an area with a copy of data. */
s7_status s7_server_core_register(s7_server_core *core, uint8_t code, uint32_t index, const uint8_t *data, size_t size,
                                  bool read_only);
s7_status s7_server_core_unregister(s7_server_core *core, uint8_t code, uint32_t index);
/* The area, or NULL. Its bytes may be read and changed in place. */
s7_server_area *s7_server_core_area(s7_server_core *core, uint8_t code, uint32_t index);

typedef struct s7_server_session s7_server_session;

/* One client's connection: create it when the client connects and free it when the connection ends. */
s7_server_session *s7_server_session_new(void);
void s7_server_session_free(s7_server_session *session);

/* Answer one S7 PDU (a turn of _handle_client): frames[] gets the PDUs to send (0, 1 or 2: the reply, then the
   first fragment request after a download request is acknowledged); free each with s7_bytes_free. */
s7_status s7_server_serve(s7_server_core *core, s7_server_session *session, const s7_server_clock *clock,
                          const uint8_t *pdu, size_t size, s7_bytes frames[2], size_t *count);

/* Feed bytes the client sent over TCP. *out gets the bytes to send back (TPKT frames: the connection
   confirmation, replies, a disconnect confirmation); *closed becomes true when the server ends the connection
   (the caller then closes the socket). Bytes of an incomplete frame wait for the next call. */
s7_status s7_server_session_feed(s7_server_core *core, s7_server_session *session, const s7_server_clock *clock,
                                 const uint8_t *data, size_t size, s7_bytes *out, bool *closed);
/* The PDU size the session negotiated (0 before setup communication). */
uint16_t s7_server_session_pdu_size(const s7_server_session *session);

#ifdef __cplusplus
}
#endif

#endif
