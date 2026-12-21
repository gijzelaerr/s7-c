/* S7-200 over PPI (python-snap7's PPIClient and PPITransport): a serial port opened with PPI's 8E1
   settings, and a client that exchanges S7 PDUs through any s7_ppi_port. The frame codecs and the
   acknowledge-and-poll exchange are in s7/ppi.h. */
#ifndef S7_PPI_CLIENT_H
#define S7_PPI_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#include "s7/ppi.h"
#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- serial port ---- */

typedef struct s7_serial s7_serial;

/* Open a serial port ("/dev/ttyUSB0", "COM3") with 8 data bits, even parity, one stop bit. timeout_ms bounds
   each read and write (python-snap7: 150 ms). */
s7_status s7_serial_open(const char *path, uint32_t baudrate, int timeout_ms, s7_serial **serial);
void s7_serial_close(s7_serial *serial);
/* The port callbacks for s7_ppi_exchange() and s7_ppi_client_new(); valid while the serial port is open. */
s7_ppi_port s7_serial_port(s7_serial *serial);

/* ---- client ---- */

typedef struct s7_ppi_client s7_ppi_client;

/* A client for the S7-200 at `station` (python-snap7: 2), as master `local_station` (0), resending an
   unacknowledged request up to `retries` times (3). The port must outlive the client. */
s7_ppi_client *s7_ppi_client_new(const s7_ppi_port *port, uint8_t station, uint8_t local_station, unsigned retries);
void s7_ppi_client_free(s7_ppi_client *client);
/* Negotiate the PDU size (240 requested, at most 246 used: the SD2 length limit). */
s7_status s7_ppi_client_connect(s7_ppi_client *client);
uint16_t s7_ppi_client_pdu_length(const s7_ppi_client *client);
/* Read `count` items (bytes; 16-bit words for AI, AQ, C and T) into out (count * item size bytes). One request:
   S7_ERR_RANGE when it does not fit the PDU (pdu - 18 bytes). */
s7_status s7_ppi_client_read_area(s7_ppi_client *client, s7_ppi_area area, uint32_t start, uint32_t count,
                                  uint8_t *out);
/* Write a non-empty multiple of the item size, at most pdu - 35 bytes. */
s7_status s7_ppi_client_write_area(s7_ppi_client *client, s7_ppi_area area, uint32_t start, const uint8_t *data,
                                   size_t size);
/* V memory (DB 1 on the wire). */
s7_status s7_ppi_client_v_read(s7_ppi_client *client, uint32_t start, uint8_t *out, size_t size);
s7_status s7_ppi_client_v_write(s7_ppi_client *client, uint32_t start, const uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif
