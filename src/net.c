#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "net.h"
#include "thread.h"

#include <string.h>

#ifdef _WIN32
#include <ws2tcpip.h>
typedef int socklen_type;
#define CLOSE closesocket
static int last_error(void) { return WSAGetLastError(); }
#define WOULD_BLOCK(e) ((e) == WSAEWOULDBLOCK || (e) == WSAEINPROGRESS)
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <arpa/inet.h>
typedef socklen_t socklen_type;
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define CLOSE close
static int last_error(void) { return errno; }
#define WOULD_BLOCK(e) ((e) == EINPROGRESS || (e) == EWOULDBLOCK || (e) == EAGAIN)
#endif

s7_status s7_net_init(void) {
#ifdef _WIN32
    static int started;
    if (!started) {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return S7_ERR_IO;
        started = 1;
    }
#endif
    return S7_OK;
}

static void set_blocking(s7_socket s, int blocking) {
#ifdef _WIN32
    u_long mode = blocking ? 0 : 1;
    ioctlsocket(s, FIONBIO, &mode);
#else
    int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK));
#endif
}

/* Wait until the socket is readable (for_write 0) or writable (1): 1 ready, 0 timeout, -1 error. */
static int wait_for(s7_socket s, int for_write, int timeout_ms) {
#ifdef _WIN32
    WSAPOLLFD p;
    p.fd = s;
    p.events = for_write ? POLLWRNORM : POLLRDNORM;
    p.revents = 0;
    int r = WSAPoll(&p, 1, timeout_ms < 0 ? -1 : timeout_ms);
#else
    struct pollfd p;
    p.fd = s;
    p.events = (short)(for_write ? POLLOUT : POLLIN);
    p.revents = 0;
    int r;
    do {
        r = poll(&p, 1, timeout_ms < 0 ? -1 : timeout_ms);
    } while (r < 0 && errno == EINTR);
#endif
    if (r < 0) return -1;
    return r > 0 ? 1 : 0;
}

s7_status s7_net_connect(const char *host, uint16_t port, int timeout_ms, s7_socket *out) {
    if (s7_net_init() != S7_OK) return S7_ERR_IO;
    *out = S7_NO_SOCKET;
    struct addrinfo hints, *list = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char service[8];
    unsigned p = port;
    int n = 0;
    char digits[6];
    do {
        digits[n++] = (char)('0' + p % 10);
        p /= 10;
    } while (p);
    for (int i = 0; i < n; i++) service[i] = digits[n - 1 - i];
    service[n] = '\0';
    if (getaddrinfo(host, service, &hints, &list) != 0 || !list) return S7_ERR_IO;
    s7_status result = S7_ERR_IO;
    for (struct addrinfo *a = list; a; a = a->ai_next) {
        s7_socket s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == S7_NO_SOCKET) continue;
        set_blocking(s, 0);
        int r = connect(s, a->ai_addr, (socklen_type)a->ai_addrlen);
        if (r != 0 && WOULD_BLOCK(last_error())) {
            int w = wait_for(s, 1, timeout_ms);
            if (w == 1) {
                int error = 0;
                socklen_type len = sizeof error;
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&error, &len);
                r = error == 0 ? 0 : -1;
            } else {
                r = -1;
                if (w == 0) result = S7_ERR_TIMEOUT;
            }
        }
        if (r == 0) {
            set_blocking(s, 1);
            int one = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
#ifdef SO_NOSIGPIPE
            setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
            *out = s;
            result = S7_OK;
            break;
        }
        CLOSE(s);
    }
    freeaddrinfo(list);
    return result;
}

s7_status s7_net_send_all(s7_socket s, const uint8_t *data, size_t size, int timeout_ms) {
    uint64_t started = s7_now_ms();
    while (size > 0) {
#ifdef MSG_DONTWAIT
        /* Usually there is room: ask only when there is not. */
        ssize_t now = send(s, data, size, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (now > 0) {
            data += now;
            size -= (size_t)now;
            continue;
        }
        if (now < 0 && errno != EINTR && !WOULD_BLOCK(errno)) return S7_ERR_IO;
#endif
        int w = wait_for(s, 1, s7_ms_left(started, timeout_ms));
        if (w == 0) return S7_ERR_TIMEOUT;
        if (w < 0) return S7_ERR_IO;
#ifdef _WIN32
        int sent = send(s, (const char *)data, size > 0x7fffffff ? 0x7fffffff : (int)size, 0);
#else
        ssize_t sent = send(s, data, size, MSG_NOSIGNAL);
#endif
        if (sent <= 0) return S7_ERR_IO;
        data += sent;
        size -= (size_t)sent;
    }
    return S7_OK;
}

s7_status s7_net_recv_some(s7_socket s, uint8_t *data, size_t size, int timeout_ms, size_t *got) {
    *got = 0;
    int w = wait_for(s, 0, timeout_ms);
    if (w == 0) return S7_ERR_TIMEOUT;
    if (w < 0) return S7_ERR_IO;
#ifdef _WIN32
    int r = recv(s, (char *)data, size > 0x7fffffff ? 0x7fffffff : (int)size, 0);
#else
    ssize_t r = recv(s, data, size, 0);
#endif
    if (r < 0) return S7_ERR_IO;
    *got = (size_t)r;
    return S7_OK;
}

s7_status s7_net_recv_exact(s7_socket s, uint8_t *data, size_t size, int timeout_ms) {
    uint64_t started = s7_now_ms();
    while (size > 0) {
        size_t got;
#ifdef MSG_DONTWAIT
        /* The rest of a frame has usually arrived with its header: wait only when it has not. */
        ssize_t now = recv(s, data, size, MSG_DONTWAIT);
        if (now == 0) return S7_ERR_CLOSED;
        if (now > 0) {
            data += now;
            size -= (size_t)now;
            continue;
        }
        if (errno != EINTR && !WOULD_BLOCK(errno)) return S7_ERR_IO;
#endif
        s7_status st = s7_net_recv_some(s, data, size, s7_ms_left(started, timeout_ms), &got);
        if (st != S7_OK) return st;
        if (got == 0) return S7_ERR_CLOSED;
        data += got;
        size -= got;
    }
    return S7_OK;
}

void s7_net_close(s7_socket s) {
    if (s != S7_NO_SOCKET) CLOSE(s);
}

s7_status s7_net_listen(const char *address, uint16_t port, s7_socket *out, uint16_t *bound_port) {
    if (s7_net_init() != S7_OK) return S7_ERR_IO;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    if (inet_pton(AF_INET, address ? address : "0.0.0.0", &a.sin_addr) != 1) return S7_ERR_ARGUMENT;
    s7_socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == S7_NO_SOCKET) return S7_ERR_IO;
#ifndef _WIN32
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 16) != 0) {
        CLOSE(s);
        return S7_ERR_IO;
    }
    socklen_type len = sizeof a;
    getsockname(s, (struct sockaddr *)&a, &len);
    if (bound_port) *bound_port = ntohs(a.sin_port);
    *out = s;
    return S7_OK;
}

s7_status s7_net_accept(s7_socket listener, int timeout_ms, s7_socket *client) {
    int w = wait_for(listener, 0, timeout_ms);
    if (w == 0) return S7_ERR_TIMEOUT;
    if (w < 0) return S7_ERR_IO;
    s7_socket c = accept(listener, NULL, NULL);
    if (c == S7_NO_SOCKET) return S7_ERR_IO;
    int one = 1;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    *client = c;
    return S7_OK;
}

s7_status s7_net_wait_readable(s7_socket s, int timeout_ms) {
    int w = wait_for(s, 0, timeout_ms);
    if (w == 0) return S7_ERR_TIMEOUT;
    return w > 0 ? S7_OK : S7_ERR_IO;
}

uint32_t s7_net_peer_ipv4(s7_socket s) {
    struct sockaddr_storage peer;
    socklen_type size = (socklen_type)sizeof peer;
    memset(&peer, 0, sizeof peer);
    if (getpeername(s, (struct sockaddr *)&peer, &size) != 0) return 0;
    const uint8_t *b = NULL;
    if (peer.ss_family == AF_INET)
        b = (const uint8_t *)&((const struct sockaddr_in *)&peer)->sin_addr;
    else if (peer.ss_family == AF_INET6) {
        const uint8_t *v6 = (const uint8_t *)&((const struct sockaddr_in6 *)&peer)->sin6_addr;
        static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
        if (memcmp(v6, mapped, 12) == 0) b = v6 + 12;
    }
    return b ? (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3] : 0;
}
