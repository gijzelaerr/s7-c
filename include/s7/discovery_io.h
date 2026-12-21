/* PROFINET DCP discovery (python-snap7's snap7.discovery, which runs pnio-dcp): Identify-All and Identify
   requests sent from a local interface, and the devices that answer. The frames go through an Ethernet link:
   a raw socket opened with s7_dcp_open() (Linux; needs CAP_NET_RAW or root) or your own callbacks (for
   example over libpcap/Npcap on Windows or BPF on macOS). The frame codecs are in s7/discovery.h. */
#ifndef S7_DISCOVERY_IO_H
#define S7_DISCOVERY_IO_H

#include <stddef.h>
#include <stdint.h>

#include "s7/discovery.h"
#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An Ethernet link: send one frame; receive one frame of EtherType 0x8892 within timeout_ms
   (S7_ERR_TIMEOUT when none came). mac is the interface's own address. */
typedef struct {
    void *context;
    uint8_t mac[6];
    s7_status (*send)(void *context, const uint8_t *frame, size_t size);
    s7_status (*receive)(void *context, uint8_t *frame, size_t capacity, size_t *size, int timeout_ms);
} s7_dcp_link;

/* A device as python-snap7's Device holds it: text NUL-terminated, addresses as dotted text ("" when the
   device sent no IP block), the MAC as "00:1b:1b:12:34:56". */
typedef struct {
    char name[256];
    char family[256];
    char ip[16];
    char netmask[16];
    char gateway[16];
    char mac[18];
} s7_dcp_result;

/* Send Identify-All and collect the answers for timeout_ms (python-snap7: whole seconds, at least 1).
   *devices (released with free()) gets them in arrival order, each station once. */
s7_status s7_dcp_discover(const s7_dcp_link *link, int timeout_ms, s7_dcp_result **devices, size_t *count);
/* Identify the device with this MAC ("00:1b:1b:12:34:56"); S7_ERR_TIMEOUT when it does not answer. */
s7_status s7_dcp_identify(const s7_dcp_link *link, const char *mac, int timeout_ms, s7_dcp_result *device);

typedef struct s7_dcp_socket s7_dcp_socket;
/* A raw Ethernet socket on the interface that holds the IPv4 address `ip`. S7_ERR_UNSUPPORTED outside
   Linux, S7_ERR_AUTH without the permission to open raw sockets. */
s7_status s7_dcp_open(const char *ip, s7_dcp_socket **socket);
void s7_dcp_close(s7_dcp_socket *socket);
s7_dcp_link s7_dcp_socket_link(s7_dcp_socket *socket);

#ifdef __cplusplus
}
#endif

#endif
