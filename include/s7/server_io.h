/* The S7 server emulator on TCP (python-snap7's Server): one listener thread and one thread per client,
   all answering from the same areas and CPU state (s7/server.h). For tests and PLC emulation, not for
   controlling equipment. */
#ifndef S7_SERVER_IO_H
#define S7_SERVER_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/server.h"
#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct s7_server s7_server;

/* A stopped server with no areas and the CPU in RUN. NULL when out of memory. */
s7_server *s7_server_new(void);
/* Stop the server if it runs and release it. Safe on NULL. */
void s7_server_free(s7_server *server);

/* Register (or replace) an area of `size` bytes with a copy of `data` (zeros when data is NULL).
   `code` is the wire area code (S7_AREA_DB, S7_AREA_PE, ...), `index` the DB number (0 for other areas). */
s7_status s7_server_register_area(s7_server *server, uint8_t code, uint32_t index, const uint8_t *data, size_t size,
                                  bool read_only);
s7_status s7_server_unregister_area(s7_server *server, uint8_t code, uint32_t index);
/* Copy bytes out of or into a registered area while the server runs; S7_ERR_RANGE outside it,
   S7_ERR_ARGUMENT for an unregistered area. */
s7_status s7_server_read_area(s7_server *server, uint8_t code, uint32_t index, size_t offset, uint8_t *out,
                              size_t size);
s7_status s7_server_write_area(s7_server *server, uint8_t code, uint32_t index, size_t offset, const uint8_t *data,
                               size_t size);

/* The CPU state (S7_SERVER_CPU_RUN, S7_SERVER_CPU_STOP or S7_SERVER_CPU_UNKNOWN). */
uint8_t s7_server_cpu_state(s7_server *server);
void s7_server_set_cpu_state(s7_server *server, uint8_t state);

/* Listen on address:port ("0.0.0.0" when address is NULL; port 0 picks a free port, which *bound_port gets
   when it is not NULL) and serve clients on background threads. S7_ERR_BUSY when it already runs. */
s7_status s7_server_start(s7_server *server, const char *address, uint16_t port, uint16_t *bound_port);
/* Stop listening, close every client connection and wait for the threads. Safe when stopped. */
void s7_server_stop(s7_server *server);
bool s7_server_running(s7_server *server);
/* The number of clients connected now. */
size_t s7_server_client_count(s7_server *server);

/* --- events (Snap7's TSrvEvent, with python-snap7's event codes) ---------------------------------------- */

#define S7_EVC_SERVER_STARTED 0x00000001u
#define S7_EVC_SERVER_STOPPED 0x00000002u
#define S7_EVC_LISTENER_CANNOT_START 0x00000004u
#define S7_EVC_CLIENT_ADDED 0x00000008u
#define S7_EVC_CLIENT_NO_ROOM 0x00000020u
#define S7_EVC_CLIENT_EXCEPTION 0x00000040u
#define S7_EVC_CLIENT_DISCONNECTED 0x00000080u
#define S7_EVC_DATA_READ 0x00020000u
#define S7_EVC_DATA_WRITE 0x00040000u

/* python-snap7's SrvArea codes, which data events carry in param1 (they differ from the wire area codes). */
#define S7_SRV_AREA_PE 0u
#define S7_SRV_AREA_PA 1u
#define S7_SRV_AREA_MK 2u
#define S7_SRV_AREA_CT 3u
#define S7_SRV_AREA_TM 4u
#define S7_SRV_AREA_DB 5u

/* One event. sender is the client's IPv4 address as a number (0 for the server's own events). A data event
   (S7_EVC_DATA_READ, S7_EVC_DATA_WRITE: an item a client read or wrote successfully) has param1 the SrvArea
   code, param2 the DB number, param3 the first byte and param4 the size in bytes. */
typedef struct s7_server_event {
    int64_t time; /* seconds since 1970 */
    uint32_t sender;
    uint32_t code;
    uint16_t ret_code;
    uint16_t param1, param2, param3, param4;
} s7_server_event;

/* Called on a server thread, one event at a time, without the server's area lock held: it may call the other
   s7_server_* functions, but not set a callback. Once a setter returns, the callback it replaced is not running. */
typedef void (*s7_server_event_callback)(void *context, const s7_server_event *event);
/* Every event that passes the event mask (Srv_SetEventsCallback); callback NULL clears it. */
void s7_server_set_events_callback(s7_server *server, s7_server_event_callback callback, void *context);
/* Data read events only, whatever the masks (Srv_SetReadEventsCallback). */
void s7_server_set_read_events_callback(s7_server *server, s7_server_event_callback callback, void *context);

/* The events that passed the log mask wait in a queue of 1024 (the oldest is dropped when it is full). Take the
   oldest: false when the queue is empty (Srv_PickEvent). */
bool s7_server_pick_event(s7_server *server, s7_server_event *event);
void s7_server_clear_events(s7_server *server);

/* Snap7's mask kinds: the event mask filters the events callback, the log mask the queue. Both start as
   0xFFFFFFFF (every event). An event passes when code & mask is not 0. */
#define S7_MASK_EVENT 0
#define S7_MASK_LOG 1
uint32_t s7_server_get_mask(s7_server *server, int kind);
s7_status s7_server_set_mask(s7_server *server, int kind, uint32_t mask);

/* python-snap7's text for an event ("Server started", "Read operation completed", ...; "Event code: 0x..."
   for others), NUL-terminated in out[0..size). Returns the length of the whole text, like snprintf. */
size_t s7_server_event_text(const s7_server_event *event, char *out, size_t size);

/* --- area locks and the read/write callback ---------------------------------------------------------------- */

/* Hold off client reads and writes of a registered area until s7_server_unlock_area() (Srv_LockArea), for
   example to change several values atomically with s7_server_write_area(). Waits while another thread holds
   the area. S7_ERR_ARGUMENT for an unregistered area. */
s7_status s7_server_lock_area(s7_server *server, uint8_t code, uint32_t index);
s7_status s7_server_unlock_area(s7_server *server, uint8_t code, uint32_t index);

/* Serve client reads and writes from a callback instead of the registered areas (Srv_SetRWAreaCallback);
   NULL goes back to the areas. See s7_server_hooks in s7/server.h for the meaning of `access` and `data`.
   Return true when served, false to answer the item with "object does not exist". Called on a server thread,
   one call at a time; it may call the other s7_server_* functions, but not set the rw callback. */
typedef bool (*s7_server_rw_callback)(void *context, uint32_t sender, const s7_server_access *access, uint8_t *data);
void s7_server_set_rw_area_callback(s7_server *server, s7_server_rw_callback callback, void *context);

/* The most clients served at once (64); one more is refused with S7_EVC_CLIENT_NO_ROOM. 0 is refused. */
s7_status s7_server_set_max_clients(s7_server *server, size_t max_clients);

#ifdef __cplusplus
}
#endif

#endif
