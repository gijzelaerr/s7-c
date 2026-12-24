/* Internal: portable blocking TCP sockets with timeouts (POSIX and Winsock). */
#ifndef S7_NET_H
#define S7_NET_H

#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef _WIN32
#include <winsock2.h>
typedef SOCKET s7_socket;
#define S7_NO_SOCKET INVALID_SOCKET
#else
typedef int s7_socket;
#define S7_NO_SOCKET (-1)
#endif

/* Start the socket library (Winsock) once; a no-op elsewhere. */
s7_status s7_net_init(void);
/* Connect to host:port within timeout_ms (every address the name resolves to, in turn). */
s7_status s7_net_connect(const char *host, uint16_t port, int timeout_ms, s7_socket *out);
s7_status s7_net_send_all(s7_socket s, const uint8_t *data, size_t size, int timeout_ms);
/* Read exactly size bytes: S7_ERR_TIMEOUT when they do not all arrive in time, S7_ERR_CLOSED at the end of
   the stream. */
s7_status s7_net_recv_exact(s7_socket s, uint8_t *data, size_t size, int timeout_ms);
/* Read what is there (at most size bytes), waiting up to timeout_ms for the first: *got is 0 at the end
   of the stream. */
s7_status s7_net_recv_some(s7_socket s, uint8_t *data, size_t size, int timeout_ms, size_t *got);
void s7_net_close(s7_socket s);
/* Wait until data (or the end of the stream) can be read: S7_ERR_TIMEOUT when none came in time. */
s7_status s7_net_wait_readable(s7_socket s, int timeout_ms);
/* Listen on address:port (port 0 picks one; *bound_port gets it). */
s7_status s7_net_listen(const char *address, uint16_t port, s7_socket *out, uint16_t *bound_port);
/* Accept a client within timeout_ms: S7_ERR_TIMEOUT when none came. */
s7_status s7_net_accept(s7_socket listener, int timeout_ms, s7_socket *client);
/* The peer's IPv4 address as a big-endian number (Snap7's event sender); 0 when it has none. */
uint32_t s7_net_peer_ipv4(s7_socket s);

#endif
