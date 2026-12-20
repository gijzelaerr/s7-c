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

#ifdef __cplusplus
}
#endif

#endif
