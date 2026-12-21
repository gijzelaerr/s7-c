/* The server emulator on TCP: python-snap7's Server threads around the protocol core of server.c. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "s7/server_io.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "buffer.h"
#include "net.h"
#include "thread.h"

#define POLL_MS 100
#define SEND_TIMEOUT_MS 5000

typedef struct client {
    s7_server *server;
    s7_socket socket;
    s7_thread thread;
    bool done;
    struct client *next;
} client;

struct s7_server {
    s7_mutex lock; /* the core, the client list and the flags */
    s7_server_core core;
    bool running;
    bool stopping;
    s7_socket listener;
    s7_thread accept_thread;
    client *clients;
    size_t client_count;
};

s7_server *s7_server_new(void) {
    s7_server *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s7_mutex_init(&s->lock);
    s7_server_core_init(&s->core, S7_SERVER_CPU_RUN);
    s->listener = S7_NO_SOCKET;
    return s;
}

void s7_server_free(s7_server *s) {
    if (!s) return;
    s7_server_stop(s);
    s7_server_core_free(&s->core);
    s7_mutex_destroy(&s->lock);
    free(s);
}

s7_status s7_server_register_area(s7_server *s, uint8_t code, uint32_t index, const uint8_t *data, size_t size,
                                  bool read_only) {
    if (!s) return S7_ERR_ARGUMENT;
    uint8_t *zeros = NULL;
    if (!data && size) {
        zeros = calloc(size, 1);
        if (!zeros) return S7_ERR_NO_MEMORY;
        data = zeros;
    }
    s7_mutex_lock(&s->lock);
    s7_status st = s7_server_core_register(&s->core, code, index, data, size, read_only);
    s7_mutex_unlock(&s->lock);
    free(zeros);
    return st;
}

s7_status s7_server_unregister_area(s7_server *s, uint8_t code, uint32_t index) {
    if (!s) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&s->lock);
    s7_status st = s7_server_core_unregister(&s->core, code, index);
    s7_mutex_unlock(&s->lock);
    return st;
}

/* Copy size bytes out of (out != NULL) or into (in != NULL) a registered area. */
static s7_status copy_area(s7_server *s, uint8_t code, uint32_t index, size_t offset, uint8_t *out, const uint8_t *in,
                           size_t size) {
    if (!s) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&s->lock);
    s7_server_area *a = s7_server_core_area(&s->core, code, index);
    s7_status st = S7_OK;
    if (!a)
        st = S7_ERR_ARGUMENT;
    else if (offset > a->size || size > a->size - offset)
        st = S7_ERR_RANGE;
    else if (size > 0 && out != NULL)
        memcpy(out, a->data + offset, size);
    else if (size > 0 && in != NULL)
        memcpy(a->data + offset, in, size);
    s7_mutex_unlock(&s->lock);
    return st;
}

s7_status s7_server_read_area(s7_server *s, uint8_t code, uint32_t index, size_t offset, uint8_t *out, size_t size) {
    if (size && !out) return S7_ERR_ARGUMENT;
    return copy_area(s, code, index, offset, out, NULL, size);
}

s7_status s7_server_write_area(s7_server *s, uint8_t code, uint32_t index, size_t offset, const uint8_t *data,
                               size_t size) {
    if (size && !data) return S7_ERR_ARGUMENT;
    return copy_area(s, code, index, offset, NULL, data, size);
}

uint8_t s7_server_cpu_state(s7_server *s) {
    if (!s) return S7_SERVER_CPU_UNKNOWN;
    s7_mutex_lock(&s->lock);
    uint8_t state = s->core.cpu;
    s7_mutex_unlock(&s->lock);
    return state;
}

void s7_server_set_cpu_state(s7_server *s, uint8_t state) {
    if (!s) return;
    s7_mutex_lock(&s->lock);
    s->core.cpu = state;
    s7_mutex_unlock(&s->lock);
}

bool s7_server_running(s7_server *s) {
    if (!s) return false;
    s7_mutex_lock(&s->lock);
    bool running = s->running;
    s7_mutex_unlock(&s->lock);
    return running;
}

size_t s7_server_client_count(s7_server *s) {
    if (!s) return 0;
    s7_mutex_lock(&s->lock);
    size_t n = s->client_count;
    s7_mutex_unlock(&s->lock);
    return n;
}

static bool stopping(s7_server *s) {
    s7_mutex_lock(&s->lock);
    bool stop = s->stopping;
    s7_mutex_unlock(&s->lock);
    return stop;
}

static void wall_clock(s7_server_clock *clock) {
    time_t now = time(NULL);
    struct tm t;
    memset(&t, 0, sizeof t);
#ifdef _WIN32
    localtime_s(&t, &now);
#else
    localtime_r(&now, &t);
#endif
    clock->year = (uint32_t)(t.tm_year + 1900);
    clock->month = (uint32_t)(t.tm_mon + 1);
    clock->day = (uint32_t)t.tm_mday;
    clock->hour = (uint32_t)t.tm_hour;
    clock->minute = (uint32_t)t.tm_min;
    clock->second = (uint32_t)(t.tm_sec > 59 ? 59 : t.tm_sec);
    clock->millisecond = 0;
    clock->weekday = (uint32_t)(t.tm_wday + 1);
}

static void serve_client(void *argument) {
    client *c = argument;
    s7_server *s = c->server;
    s7_server_session *session = s7_server_session_new();
    uint8_t buffer[4096];
    while (session && !stopping(s)) {
        size_t got;
        s7_status st = s7_net_recv_some(c->socket, buffer, sizeof buffer, POLL_MS, &got);
        if (st == S7_ERR_TIMEOUT) continue;
        if (st != S7_OK || got == 0) break;
        s7_server_clock clock;
        wall_clock(&clock);
        s7_bytes out = {NULL, 0};
        bool closed = false;
        s7_mutex_lock(&s->lock);
        st = s7_server_session_feed(&s->core, session, &clock, buffer, got, &out, &closed);
        s7_mutex_unlock(&s->lock);
        if (st == S7_OK && out.size) st = s7_net_send_all(c->socket, out.data, out.size, SEND_TIMEOUT_MS);
        s7_bytes_free(&out);
        if (st != S7_OK || closed) break;
    }
    s7_server_session_free(session);
    s7_mutex_lock(&s->lock);
    s7_net_close(c->socket);
    c->socket = S7_NO_SOCKET;
    c->done = true;
    s->client_count--;
    s7_mutex_unlock(&s->lock);
}

/* Join and free the clients whose threads have ended (all of them when `all`). */
static void reap(s7_server *s, bool all) {
    for (;;) {
        client *finished = NULL;
        s7_mutex_lock(&s->lock);
        for (client **p = &s->clients; *p; p = &(*p)->next)
            if (all || (*p)->done) {
                finished = *p;
                *p = finished->next;
                break;
            }
        s7_mutex_unlock(&s->lock);
        if (!finished) return;
        s7_thread_join(finished->thread);
        free(finished);
    }
}

static void accept_loop(void *argument) {
    s7_server *s = argument;
    while (!stopping(s)) {
        reap(s, false);
        s7_socket socket;
        s7_status st = s7_net_accept(s->listener, POLL_MS, &socket);
        if (st != S7_OK) continue;
        client *c = calloc(1, sizeof *c);
        if (!c) {
            s7_net_close(socket);
            continue;
        }
        c->server = s;
        c->socket = socket;
        s7_mutex_lock(&s->lock);
        s->client_count++;
        bool started = s7_thread_start(&c->thread, serve_client, c);
        if (started) {
            c->next = s->clients;
            s->clients = c;
        } else {
            s->client_count--;
        }
        s7_mutex_unlock(&s->lock);
        if (!started) {
            s7_net_close(socket);
            free(c);
        }
    }
    reap(s, true);
}

s7_status s7_server_start(s7_server *s, const char *address, uint16_t port, uint16_t *bound_port) {
    if (!s) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&s->lock);
    bool running = s->running;
    s7_mutex_unlock(&s->lock);
    if (running) return S7_ERR_BUSY;
    uint16_t bound = 0;
    S7_TRY(s7_net_listen(address ? address : "0.0.0.0", port, &s->listener, &bound));
    s7_mutex_lock(&s->lock);
    s->stopping = false;
    s->running = true;
    s7_mutex_unlock(&s->lock);
    if (!s7_thread_start(&s->accept_thread, accept_loop, s)) {
        s7_net_close(s->listener);
        s->listener = S7_NO_SOCKET;
        s7_mutex_lock(&s->lock);
        s->running = false;
        s7_mutex_unlock(&s->lock);
        return S7_ERR_NO_MEMORY;
    }
    if (bound_port) *bound_port = bound;
    return S7_OK;
}

void s7_server_stop(s7_server *s) {
    if (!s) return;
    s7_mutex_lock(&s->lock);
    bool running = s->running;
    s->stopping = true;
    s7_mutex_unlock(&s->lock);
    if (!running) return;
    s7_thread_join(s->accept_thread);
    s7_net_close(s->listener);
    s->listener = S7_NO_SOCKET;
    s7_mutex_lock(&s->lock);
    s->running = false;
    s7_mutex_unlock(&s->lock);
}
