/* PN-DCP Identify over an Ethernet link, and a Linux raw socket for it. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "s7/discovery_io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "buffer.h"
#include "thread.h"

#define MAX_FRAME 1518

static uint32_t next_xid(void) {
    static uint32_t xid;
    if (xid == 0) xid = (uint32_t)time(NULL) ^ 0x5a5a0000u;
    xid++;
    if (xid == 0) xid = 1;
    return xid;
}

static void copy_text(char *out, size_t capacity, const uint8_t *text, size_t size) {
    if (size >= capacity) size = capacity - 1;
    if (size) memcpy(out, text, size);
    out[size] = '\0';
}

static void ip_text(char out[16], const uint8_t ip[4]) {
    snprintf(out, 16, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static void to_result(const s7_dcp_device *d, s7_dcp_result *r) {
    memset(r, 0, sizeof *r);
    copy_text(r->name, sizeof r->name, d->name, d->name_size);
    copy_text(r->family, sizeof r->family, d->family, d->family_size);
    if (d->has_ip) {
        ip_text(r->ip, d->ip);
        ip_text(r->netmask, d->netmask);
        ip_text(r->gateway, d->gateway);
    }
    snprintf(r->mac, sizeof r->mac, "%02x:%02x:%02x:%02x:%02x:%02x", d->mac[0], d->mac[1], d->mac[2], d->mac[3],
             d->mac[4], d->mac[5]);
}

static s7_status send_identify(const s7_dcp_link *link, const uint8_t dst[6], uint32_t xid) {
    s7_bytes request;
    S7_TRY(s7_dcp_identify_request(dst, link->mac, xid, &request));
    /* Pad to the Ethernet minimum of 60 bytes (without the frame check sequence). */
    uint8_t frame[60];
    memset(frame, 0, sizeof frame);
    size_t n = request.size < sizeof frame ? request.size : sizeof frame;
    memcpy(frame, request.data, n);
    s7_bytes_free(&request);
    return link->send(link->context, frame, request.size > sizeof frame ? request.size : sizeof frame);
}

/* Collect Identify responses to xid until the deadline; stop after the first when `first_only`. */
static s7_status collect(const s7_dcp_link *link, uint32_t xid, int timeout_ms, bool first_only, s7_dcp_result **out,
                         size_t *count) {
    *out = NULL;
    *count = 0;
    size_t capacity = 0;
    uint64_t deadline = s7_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);
    uint8_t *frame = malloc(MAX_FRAME);
    if (!frame) return S7_ERR_NO_MEMORY;
    s7_status st = S7_OK;
    for (;;) {
        uint64_t now = s7_now_ms();
        if (now >= deadline) break;
        size_t size = 0;
        st = link->receive(link->context, frame, MAX_FRAME, &size, (int)(deadline - now));
        if (st == S7_ERR_TIMEOUT) {
            st = S7_OK;
            break;
        }
        if (st != S7_OK) break;
        s7_dcp_device device;
        bool mine = false;
        /* python-snap7 skips frames it cannot parse */
        if (s7_dcp_parse_response(link->mac, xid, frame, size, &device, &mine) != S7_OK || !mine) continue;
        s7_dcp_result result;
        to_result(&device, &result);
        bool seen = false;
        for (size_t i = 0; i < *count; i++)
            if (strcmp((*out)[i].mac, result.mac) == 0) seen = true;
        if (seen) continue;
        if (*count == capacity) {
            size_t grown_capacity = capacity ? capacity * 2 : 8;
            s7_dcp_result *grown = realloc(*out, grown_capacity * sizeof *grown);
            if (!grown) {
                st = S7_ERR_NO_MEMORY;
                break;
            }
            *out = grown;
            capacity = grown_capacity;
        }
        (*out)[(*count)++] = result;
        if (first_only) break;
    }
    free(frame);
    if (st != S7_OK) {
        free(*out);
        *out = NULL;
        *count = 0;
    }
    return st;
}

s7_status s7_dcp_discover(const s7_dcp_link *link, int timeout_ms, s7_dcp_result **devices, size_t *count) {
    if (!link || !link->send || !link->receive || !devices || !count) return S7_ERR_ARGUMENT;
    *devices = NULL;
    *count = 0;
    uint32_t xid = next_xid();
    S7_TRY(send_identify(link, s7_dcp_identify_multicast, xid));
    return collect(link, xid, timeout_ms, false, devices, count);
}

static bool parse_mac(const char *text, uint8_t mac[6]) {
    unsigned v[6];
    char tail;
    if (!text || sscanf(text, "%2x%*[:-]%2x%*[:-]%2x%*[:-]%2x%*[:-]%2x%*[:-]%2x%c", &v[0], &v[1], &v[2], &v[3], &v[4],
                        &v[5], &tail) != 6)
        return false;
    for (int i = 0; i < 6; i++) mac[i] = (uint8_t)v[i];
    return true;
}

s7_status s7_dcp_identify(const s7_dcp_link *link, const char *mac, int timeout_ms, s7_dcp_result *device) {
    if (!link || !link->send || !link->receive || !device) return S7_ERR_ARGUMENT;
    uint8_t dst[6];
    if (!parse_mac(mac, dst)) return S7_ERR_ARGUMENT;
    uint32_t xid = next_xid();
    S7_TRY(send_identify(link, dst, xid));
    s7_dcp_result *found = NULL;
    size_t count = 0;
    S7_TRY(collect(link, xid, timeout_ms, true, &found, &count));
    if (count == 0) {
        free(found);
        return S7_ERR_TIMEOUT;
    }
    *device = found[0];
    free(found);
    return S7_OK;
}

#if defined(__linux__)
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

struct s7_dcp_socket {
    int fd;
    int ifindex;
    uint8_t mac[6];
};

s7_status s7_dcp_open(const char *ip, s7_dcp_socket **out) {
    if (!ip || !out) return S7_ERR_ARGUMENT;
    struct in_addr wanted;
    if (inet_pton(AF_INET, ip, &wanted) != 1) return S7_ERR_ARGUMENT;
    struct ifaddrs *list;
    if (getifaddrs(&list) != 0) return S7_ERR_IO;
    char name[IF_NAMESIZE + 1] = "";
    for (struct ifaddrs *a = list; a; a = a->ifa_next)
        if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET &&
            ((struct sockaddr_in *)(void *)a->ifa_addr)->sin_addr.s_addr == wanted.s_addr) {
            size_t length = strlen(a->ifa_name);
            if (length < sizeof name) memcpy(name, a->ifa_name, length + 1);
            break;
        }
    freeifaddrs(list);
    if (!name[0]) return S7_ERR_ARGUMENT;
    int fd = socket(AF_PACKET, SOCK_RAW, htons(S7_DCP_ETHERTYPE));
    if (fd < 0) return errno == EPERM || errno == EACCES ? S7_ERR_AUTH : S7_ERR_IO;
    struct ifreq request;
    memset(&request, 0, sizeof request);
    memcpy(request.ifr_name, name, strlen(name) < sizeof request.ifr_name ? strlen(name) + 1 : sizeof request.ifr_name - 1);
    s7_dcp_socket *s = calloc(1, sizeof *s);
    if (!s) {
        close(fd);
        return S7_ERR_NO_MEMORY;
    }
    if (ioctl(fd, SIOCGIFINDEX, &request) != 0) goto fail;
    s->ifindex = request.ifr_ifindex;
    if (ioctl(fd, SIOCGIFHWADDR, &request) != 0) goto fail;
    memcpy(s->mac, request.ifr_hwaddr.sa_data, 6);
    struct sockaddr_ll bind_to;
    memset(&bind_to, 0, sizeof bind_to);
    bind_to.sll_family = AF_PACKET;
    bind_to.sll_protocol = htons(S7_DCP_ETHERTYPE);
    bind_to.sll_ifindex = s->ifindex;
    if (bind(fd, (struct sockaddr *)&bind_to, sizeof bind_to) != 0) goto fail;
    s->fd = fd;
    *out = s;
    return S7_OK;
fail:
    close(fd);
    free(s);
    return S7_ERR_IO;
}

void s7_dcp_close(s7_dcp_socket *s) {
    if (!s) return;
    close(s->fd);
    free(s);
}

static s7_status raw_send(void *context, const uint8_t *frame, size_t size) {
    s7_dcp_socket *s = context;
    struct sockaddr_ll to;
    memset(&to, 0, sizeof to);
    to.sll_family = AF_PACKET;
    to.sll_ifindex = s->ifindex;
    to.sll_halen = 6;
    memcpy(to.sll_addr, frame, 6);
    ssize_t n = sendto(s->fd, frame, size, 0, (struct sockaddr *)&to, sizeof to);
    return n == (ssize_t)size ? S7_OK : S7_ERR_IO;
}

static s7_status raw_receive(void *context, uint8_t *frame, size_t capacity, size_t *size, int timeout_ms) {
    s7_dcp_socket *s = context;
    struct pollfd p = {s->fd, POLLIN, 0};
    int r;
    do {
        r = poll(&p, 1, timeout_ms);
    } while (r < 0 && errno == EINTR);
    if (r < 0) return S7_ERR_IO;
    if (r == 0) return S7_ERR_TIMEOUT;
    ssize_t n = recv(s->fd, frame, capacity, 0);
    if (n < 0) return S7_ERR_IO;
    *size = (size_t)n;
    return S7_OK;
}

s7_dcp_link s7_dcp_socket_link(s7_dcp_socket *s) {
    s7_dcp_link link;
    memset(&link, 0, sizeof link);
    if (!s) return link;
    link.context = s;
    memcpy(link.mac, s->mac, 6);
    link.send = raw_send;
    link.receive = raw_receive;
    return link;
}
#else
struct s7_dcp_socket {
    int unused;
};

s7_status s7_dcp_open(const char *ip, s7_dcp_socket **out) {
    (void)ip;
    if (out) *out = NULL;
    return S7_ERR_UNSUPPORTED;
}

void s7_dcp_close(s7_dcp_socket *s) { (void)s; }

s7_dcp_link s7_dcp_socket_link(s7_dcp_socket *s) {
    s7_dcp_link link;
    (void)s;
    memset(&link, 0, sizeof link);
    return link;
}
#endif
