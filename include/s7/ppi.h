/* S7-200 PPI (point-to-point interface) over a serial line, as python-snap7's snap7.ppi speaks it:
   FDL frames (SC, SD1, SD2, SD3), the request/acknowledge/poll exchange and the S7 PDUs PPIClient sends. */
#ifndef S7_PPI_H
#define S7_PPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

#define S7_PPI_MAX_STATION 126u
/* The longest frame: an SD2 frame with a 255-byte body. */
#define S7_PPI_MAX_FRAME 261u

typedef enum { S7_PPI_SC, S7_PPI_SD1, S7_PPI_SD2, S7_PPI_SD3 } s7_ppi_frame_type;

/* A decoded frame; payload points into the decoded bytes. SC has no addresses. */
typedef struct {
    s7_ppi_frame_type type;
    uint8_t destination;
    uint8_t source;
    uint8_t control;
    const uint8_t *payload;
    size_t payload_size;
} s7_ppi_frame;

/* Decode exactly one frame: delimiters, lengths and checksum are checked, station addresses are not. */
s7_status s7_ppi_decode_frame(const uint8_t *data, size_t size, s7_ppi_frame *frame);

/* Encode frames. Stations must be 0 to 126; an SD2 payload at most 246 bytes, an SD3 payload exactly 8. */
s7_status s7_ppi_encode_sd1(uint8_t destination, uint8_t source, uint8_t control, s7_bytes *out);
s7_status s7_ppi_encode_sd2(uint8_t destination, uint8_t source, uint8_t control, const uint8_t *payload, size_t size,
                            s7_bytes *out);
s7_status s7_ppi_encode_sd3(uint8_t destination, uint8_t source, uint8_t control, const uint8_t *payload, size_t size,
                            s7_bytes *out);

/* A serial port. read fills exactly `size` bytes or returns S7_ERR_TIMEOUT (the bytes it did get are lost). */
typedef struct {
    void *context;
    s7_status (*write)(void *context, const uint8_t *data, size_t size);
    s7_status (*read)(void *context, uint8_t *data, size_t size);
} s7_ppi_port;

/* Read one frame from the port into raw[0..*raw_size) and decode it into *frame.
   S7_ERR_TIMEOUT when the port runs dry, S7_ERR_PROTOCOL for bytes that are no frame (they are consumed). */
s7_status s7_ppi_read_frame(const s7_ppi_port *port, uint8_t raw[S7_PPI_MAX_FRAME], size_t *raw_size,
                            s7_ppi_frame *frame);

typedef struct {
    uint8_t station;       /* the S7-200's address */
    uint8_t local_station; /* this master's address */
    unsigned retries;
} s7_ppi_link;

/* Send pdu in an SD2 request, wait for the SC acknowledgement (resending up to `retries` times), then poll
   with SD1 frames until the station answers with an SD2 frame; *reply gets its payload.
   S7_ERR_TIMEOUT when the station stays silent, S7_ERR_PROTOCOL for an unexpected frame,
   S7_ERR_RANGE when the request cannot be framed. */
s7_status s7_ppi_exchange(const s7_ppi_port *port, const s7_ppi_link *link, const uint8_t *pdu, size_t size,
                          s7_bytes *reply);

typedef enum {
    S7_PPI_AREA_S,
    S7_PPI_AREA_SM,
    S7_PPI_AREA_AI,
    S7_PPI_AREA_AQ,
    S7_PPI_AREA_I,
    S7_PPI_AREA_Q,
    S7_PPI_AREA_M,
    S7_PPI_AREA_V,
    S7_PPI_AREA_C,
    S7_PPI_AREA_T
} s7_ppi_area;

/* The S7 PDU PPIClient.read_area sends: count items (bytes, or words for AI/AQ, or counters/timers). */
s7_status s7_ppi_read_request(uint16_t ref, s7_ppi_area area, uint32_t start, uint32_t count, uint32_t pdu_size,
                              s7_bytes *out);
/* The S7 PDU PPIClient.write_area sends. */
s7_status s7_ppi_write_request(uint16_t ref, s7_ppi_area area, uint32_t start, const uint8_t *data, size_t size,
                               uint32_t pdu_size, s7_bytes *out);
/* The bytes of one item of the area (1, or 2 for AI, AQ, C and T). */
size_t s7_ppi_item_size(s7_ppi_area area);

#ifdef __cplusplus
}
#endif

#endif
