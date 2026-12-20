/* PROFINET DCP Identify, as python-snap7's discovery sends and reads it (through pnio-dcp):
   the Ethernet frames only; sending them needs a raw socket the caller opens. */
#ifndef S7_DISCOVERY_H
#define S7_DISCOVERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The multicast address of an Identify-All request, and the EtherType of PROFINET. */
extern const uint8_t s7_dcp_identify_multicast[6];
#define S7_DCP_ETHERTYPE 0x8892u

/* The Identify request to dst (s7_dcp_identify_multicast for every device) from src. */
s7_status s7_dcp_identify_request(const uint8_t dst[6], const uint8_t src[6], uint32_t xid, s7_bytes *out);

/* What python-snap7's Device holds. name and family point into the response (UTF-8, trailing zeros
   removed, not NUL-terminated); has_ip is false when the response carried no IP block. */
typedef struct {
    const uint8_t *name;
    size_t name_size;
    const uint8_t *family;
    size_t family_size;
    bool has_ip;
    uint8_t ip[4];
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t mac[6];
} s7_dcp_device;

/* Read an Ethernet frame received on the interface with address mac after the request xid.
   *mine is false (and S7_OK) for an Identify response to another request or another station;
   S7_ERR_MALFORMED for a frame that is no Identify response, or whose name or family is not UTF-8. */
s7_status s7_dcp_parse_response(const uint8_t mac[6], uint32_t xid, const uint8_t *data, size_t size,
                                s7_dcp_device *device, bool *mine);

#ifdef __cplusplus
}
#endif

#endif
