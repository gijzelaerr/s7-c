/* LOGO! 0BA7/0BA8 and later over ISO-on-TCP (python-snap7's Logo): VM addresses read and written in DB 1
   through a client connected with explicit TSAPs. The address codecs are in s7/logo.h. */
#ifndef S7_LOGO_CLIENT_H
#define S7_LOGO_CLIENT_H

#include <stdint.h>

#include "s7/client.h"
#include "s7/logo.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Connect `client` to a LOGO! at host:port with the client's TSAP (e.g. 0x1000 for 10.00) and the LOGO!'s
   (e.g. 0x2000 for 20.00), as configured in LOGO!Soft Comfort. */
s7_status s7_logo_connect(s7_client *client, const char *host, uint16_t local_tsap, uint16_t logo_tsap, uint16_t port,
                          int timeout_ms);
/* Read a VM address ("V10.3", "V5", "VW20", "VD8"): a bit (0/1), an unsigned byte, or a signed word or
   double word. */
s7_status s7_logo_read(s7_client *client, const char *address, int32_t *value);
/* Write a VM address; a bit write reads the byte first and changes only the bit (set when value > 0). */
s7_status s7_logo_write(s7_client *client, const char *address, int64_t value);

#ifdef __cplusplus
}
#endif

#endif
