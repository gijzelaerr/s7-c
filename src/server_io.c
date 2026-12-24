/* The server emulator on TCP: python-snap7's Server threads around the protocol core of server.c. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "s7/server_io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "buffer.h"
#include "net.h"
#include "thread.h"

#define POLL_MS 100
#define SEND_TIMEOUT_MS 5000
#define EVENT_QUEUE_CAPACITY 1024u
#define DEFAULT_MAX_CLIENTS 64u

typedef struct client {
    s7_server *server;
    s7_socket socket;
    s7_thread thread;
    uint32_t sender;
    bool done;
    s7_server_event *pending; /* data events of the PDU being answered, delivered once the lock is released */
    size_t pending_count, pending_capacity;
    struct client *next;
} client;

typedef struct {
    uint8_t code;
    uint32_t index;
} area_key;

struct s7_server {
    s7_mutex lock; /* the core, the client list, the area locks and the flags */
    s7_server_core core;
    s7_server_hooks hooks;
    client *current; /* the client whose PDU is being answered (under lock) */
    bool running;
    bool stopping;
    s7_socket listener;
    s7_thread accept_thread;
    client *clients;
    size_t client_count;
    size_t max_clients;
    area_key *locked;
    size_t locked_count, locked_capacity;

    s7_mutex event_lock; /* the queue, the masks and the callbacks */
    s7_server_event queue[EVENT_QUEUE_CAPACITY];
    size_t queue_head, queue_count;
    uint32_t event_mask, log_mask;
    s7_server_event_callback on_event, on_read;
    void *event_context, *read_context;
    s7_mutex callback_lock; /* one event callback at a time; taken before event_lock */
    s7_server_rw_callback on_rw; /* under rw_lock (and lock, so the core sees hooks.rw change with it) */
    void *rw_context;
    s7_mutex rw_lock; /* one rw callback at a time; taken before lock */
};

static bool hook_before(void *context, uint8_t code, uint32_t index);
static bool hook_rw(void *context, const s7_server_access *access, uint8_t *data);
static void hook_after(void *context, const s7_server_access *access);

s7_server *s7_server_new(void) {
    s7_server *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s7_mutex_init(&s->lock);
    s7_mutex_init(&s->event_lock);
    s7_mutex_init(&s->callback_lock);
    s7_mutex_init(&s->rw_lock);
    s7_server_core_init(&s->core, S7_SERVER_CPU_RUN);
    s->hooks = (s7_server_hooks){s, hook_before, NULL, hook_after};
    s->core.hooks = &s->hooks;
    s->listener = S7_NO_SOCKET;
    s->max_clients = DEFAULT_MAX_CLIENTS;
    s->event_mask = s->log_mask = 0xFFFFFFFFu;
    return s;
}

void s7_server_free(s7_server *s) {
    if (!s) return;
    s7_server_stop(s);
    s7_server_core_free(&s->core);
    free(s->locked);
    s7_mutex_destroy(&s->rw_lock);
    s7_mutex_destroy(&s->callback_lock);
    s7_mutex_destroy(&s->event_lock);
    s7_mutex_destroy(&s->lock);
    free(s);
}

/* ---- events ---- */

/* Queue an event and call the callbacks. callback_lock is held throughout, so that a setter that returned
   leaves no call of the callback it replaced running. */
static void deliver(s7_server *s, const s7_server_event *e) {
    s7_mutex_lock(&s->callback_lock);
    s7_mutex_lock(&s->event_lock);
    if (e->code & s->log_mask) {
        if (s->queue_count == EVENT_QUEUE_CAPACITY) { /* drop the oldest */
            s->queue_head = (s->queue_head + 1) % EVENT_QUEUE_CAPACITY;
            s->queue_count--;
        }
        s->queue[(s->queue_head + s->queue_count) % EVENT_QUEUE_CAPACITY] = *e;
        s->queue_count++;
    }
    s7_server_event_callback on_event = (e->code & s->event_mask) ? s->on_event : NULL;
    s7_server_event_callback on_read = e->code == S7_EVC_DATA_READ ? s->on_read : NULL;
    void *event_context = s->event_context, *read_context = s->read_context;
    s7_mutex_unlock(&s->event_lock);
    if (on_read) on_read(read_context, e);
    if (on_event) on_event(event_context, e);
    s7_mutex_unlock(&s->callback_lock);
}

static s7_server_event make_event(uint32_t code, uint32_t sender) {
    s7_server_event e;
    memset(&e, 0, sizeof e);
    e.time = (int64_t)time(NULL);
    e.sender = sender;
    e.code = code;
    return e;
}

static void emit(s7_server *s, uint32_t code, uint32_t sender) {
    s7_server_event e = make_event(code, sender);
    deliver(s, &e);
}

static uint16_t srv_area(uint8_t code) {
    switch (code) {
    case 0x81: return S7_SRV_AREA_PE;
    case 0x82: return S7_SRV_AREA_PA;
    case 0x83: return S7_SRV_AREA_MK;
    case 0x1C: return S7_SRV_AREA_CT;
    case 0x1D: return S7_SRV_AREA_TM;
    default: return S7_SRV_AREA_DB;
    }
}

/* ---- the core's hooks, called with s->lock held while a client's PDU is answered ---- */

static bool area_locked(const s7_server *s, uint8_t code, uint32_t index) {
    for (size_t i = 0; i < s->locked_count; i++)
        if (s->locked[i].code == code && s->locked[i].index == index) return true;
    return false;
}

/* Wait until the area is unlocked; false when the server stops first, so a stop does not wait for the lock. */
static bool hook_before(void *context, uint8_t code, uint32_t index) {
    s7_server *s = context;
    client *me = s->current;
    while (area_locked(s, code, index)) {
        if (s->stopping) return false;
        s7_mutex_unlock(&s->lock);
        s7_sleep_ms(1);
        s7_mutex_lock(&s->lock);
        s->current = me;
    }
    return true;
}

static bool hook_rw(void *context, const s7_server_access *access, uint8_t *data) {
    s7_server *s = context;
    client *me = s->current;
    /* the callback runs without the server lock, so it may call the s7_server_* functions (lock order:
       rw_lock, then lock) */
    s7_mutex_unlock(&s->lock);
    s7_mutex_lock(&s->rw_lock);
    bool served = s->on_rw ? s->on_rw(s->rw_context, me ? me->sender : 0, access, data) : false;
    s7_mutex_unlock(&s->rw_lock);
    s7_mutex_lock(&s->lock);
    s->current = me;
    return served;
}

static void hook_after(void *context, const s7_server_access *access) {
    s7_server *s = context;
    client *c = s->current;
    if (!c || access->result != 0xFF) return;
    if (c->pending_count == c->pending_capacity) {
        size_t capacity = c->pending_capacity ? c->pending_capacity * 2 : 8;
        s7_server_event *grown = realloc(c->pending, capacity * sizeof *grown);
        if (!grown) return;
        c->pending = grown;
        c->pending_capacity = capacity;
    }
    s7_server_event e = make_event(access->write ? S7_EVC_DATA_WRITE : S7_EVC_DATA_READ, c->sender);
    e.param1 = srv_area(access->code);
    e.param2 = (uint16_t)access->index;
    e.param3 = (uint16_t)access->start;
    e.param4 = (uint16_t)access->size;
    c->pending[c->pending_count++] = e;
}

void s7_server_set_events_callback(s7_server *s, s7_server_event_callback callback, void *context) {
    if (!s) return;
    s7_mutex_lock(&s->callback_lock);
    s7_mutex_lock(&s->event_lock);
    s->on_event = callback;
    s->event_context = context;
    s7_mutex_unlock(&s->event_lock);
    s7_mutex_unlock(&s->callback_lock);
}

void s7_server_set_read_events_callback(s7_server *s, s7_server_event_callback callback, void *context) {
    if (!s) return;
    s7_mutex_lock(&s->callback_lock);
    s7_mutex_lock(&s->event_lock);
    s->on_read = callback;
    s->read_context = context;
    s7_mutex_unlock(&s->event_lock);
    s7_mutex_unlock(&s->callback_lock);
}

void s7_server_set_rw_area_callback(s7_server *s, s7_server_rw_callback callback, void *context) {
    if (!s) return;
    s7_mutex_lock(&s->rw_lock);
    s7_mutex_lock(&s->lock);
    s->on_rw = callback;
    s->rw_context = context;
    s->hooks.rw = callback ? hook_rw : NULL;
    s7_mutex_unlock(&s->lock);
    s7_mutex_unlock(&s->rw_lock);
}

bool s7_server_pick_event(s7_server *s, s7_server_event *event) {
    if (!s || !event) return false;
    s7_mutex_lock(&s->event_lock);
    bool found = s->queue_count > 0;
    if (found) {
        *event = s->queue[s->queue_head];
        s->queue_head = (s->queue_head + 1) % EVENT_QUEUE_CAPACITY;
        s->queue_count--;
    }
    s7_mutex_unlock(&s->event_lock);
    return found;
}

void s7_server_clear_events(s7_server *s) {
    if (!s) return;
    s7_mutex_lock(&s->event_lock);
    s->queue_head = s->queue_count = 0;
    s7_mutex_unlock(&s->event_lock);
}

uint32_t s7_server_get_mask(s7_server *s, int kind) {
    if (!s || (kind != S7_MASK_EVENT && kind != S7_MASK_LOG)) return 0;
    s7_mutex_lock(&s->event_lock);
    uint32_t mask = kind == S7_MASK_EVENT ? s->event_mask : s->log_mask;
    s7_mutex_unlock(&s->event_lock);
    return mask;
}

s7_status s7_server_set_mask(s7_server *s, int kind, uint32_t mask) {
    if (!s || (kind != S7_MASK_EVENT && kind != S7_MASK_LOG)) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&s->event_lock);
    if (kind == S7_MASK_EVENT)
        s->event_mask = mask;
    else
        s->log_mask = mask;
    s7_mutex_unlock(&s->event_lock);
    return S7_OK;
}

size_t s7_server_event_text(const s7_server_event *e, char *out, size_t size) {
    const char *text = NULL;
    switch (e ? e->code : 0) {
    case S7_EVC_SERVER_STARTED: text = "Server started"; break;
    case S7_EVC_SERVER_STOPPED: text = "Server stopped"; break;
    case S7_EVC_LISTENER_CANNOT_START: text = "Listener cannot start"; break;
    case S7_EVC_CLIENT_ADDED: text = "Client connected"; break;
    case S7_EVC_CLIENT_NO_ROOM: text = "Client rejected: no room"; break;
    case S7_EVC_CLIENT_EXCEPTION: text = "Client exception"; break;
    case S7_EVC_CLIENT_DISCONNECTED: text = "Client disconnected"; break;
    case S7_EVC_DATA_READ: text = "Read operation completed"; break;
    case S7_EVC_DATA_WRITE: text = "Write operation completed"; break;
    default: break;
    }
    char buffer[32];
    if (!text) {
        snprintf(buffer, sizeof buffer, "Event code: %#08lx", (unsigned long)(e ? e->code : 0));
        text = buffer;
    }
    size_t length = strlen(text);
    if (out && size) {
        size_t n = length < size - 1 ? length : size - 1;
        memcpy(out, text, n);
        out[n] = '\0';
    }
    return length;
}

s7_status s7_server_lock_area(s7_server *s, uint8_t code, uint32_t index) {
    if (!s) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&s->lock);
    while (area_locked(s, code, index)) {
        s7_mutex_unlock(&s->lock);
        s7_sleep_ms(1);
        s7_mutex_lock(&s->lock);
    }
    s7_status st = S7_OK;
    if (!s7_server_core_area(&s->core, code, index))
        st = S7_ERR_ARGUMENT;
    else if (s->locked_count == s->locked_capacity) {
        size_t capacity = s->locked_capacity ? s->locked_capacity * 2 : 4;
        area_key *grown = realloc(s->locked, capacity * sizeof *grown);
        if (!grown)
            st = S7_ERR_NO_MEMORY;
        else {
            s->locked = grown;
            s->locked_capacity = capacity;
        }
    }
    if (st == S7_OK) s->locked[s->locked_count++] = (area_key){code, index};
    s7_mutex_unlock(&s->lock);
    return st;
}

s7_status s7_server_unlock_area(s7_server *s, uint8_t code, uint32_t index) {
    if (!s) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&s->lock);
    s7_status st = S7_ERR_ARGUMENT;
    for (size_t i = 0; i < s->locked_count; i++)
        if (s->locked[i].code == code && s->locked[i].index == index) {
            s->locked[i] = s->locked[--s->locked_count];
            st = S7_OK;
            break;
        }
    s7_mutex_unlock(&s->lock);
    return st;
}

s7_status s7_server_set_max_clients(s7_server *s, size_t max_clients) {
    if (!s || max_clients == 0) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&s->lock);
    s->max_clients = max_clients;
    s7_mutex_unlock(&s->lock);
    return S7_OK;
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
        s->current = c;
        st = s7_server_session_feed(&s->core, session, &clock, buffer, got, &out, &closed);
        s->current = NULL;
        s7_mutex_unlock(&s->lock);
        /* events first, as python-snap7 does: a client that has its reply finds the events delivered */
        for (size_t i = 0; i < c->pending_count; i++) deliver(s, &c->pending[i]);
        c->pending_count = 0;
        s7_status sent = S7_OK;
        if (st == S7_OK && out.size) sent = s7_net_send_all(c->socket, out.data, out.size, SEND_TIMEOUT_MS);
        s7_bytes_free(&out);
        if (st != S7_OK) emit(s, S7_EVC_CLIENT_EXCEPTION, c->sender);
        if (st != S7_OK || sent != S7_OK || closed) break;
    }
    s7_server_session_free(session);
    s7_mutex_lock(&s->lock);
    s7_net_close(c->socket);
    c->socket = S7_NO_SOCKET;
    s->client_count--;
    s7_mutex_unlock(&s->lock);
    emit(s, S7_EVC_CLIENT_DISCONNECTED, c->sender);
    s7_mutex_lock(&s->lock);
    c->done = true;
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
        free(finished->pending);
        free(finished);
    }
}

static void accept_loop(void *argument) {
    s7_server *s = argument;
    while (!stopping(s)) {
        reap(s, false);
        s7_socket socket;
        s7_status st = s7_net_accept(s->listener, POLL_MS, &socket);
        if (st != S7_OK) {
            /* e.g. out of file descriptors: the listener stays readable, so do not spin on it */
            if (st != S7_ERR_TIMEOUT) s7_sleep_ms(10);
            continue;
        }
        client *c = calloc(1, sizeof *c);
        if (!c) {
            s7_net_close(socket);
            continue;
        }
        c->server = s;
        c->socket = socket;
        c->sender = s7_net_peer_ipv4(socket);
        s7_mutex_lock(&s->lock);
        bool room = s->client_count < s->max_clients;
        s7_mutex_unlock(&s->lock);
        if (!room) {
            emit(s, S7_EVC_CLIENT_NO_ROOM, c->sender);
            s7_net_close(socket);
            free(c);
            continue;
        }
        emit(s, S7_EVC_CLIENT_ADDED, c->sender);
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
    s7_status listened = s7_net_listen(address ? address : "0.0.0.0", port, &s->listener, &bound);
    if (listened != S7_OK) {
        emit(s, S7_EVC_LISTENER_CANNOT_START, 0);
        return listened;
    }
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
    emit(s, S7_EVC_SERVER_STARTED, 0);
    return S7_OK;
}

void s7_server_stop(s7_server *s) {
    if (!s) return;
    s7_mutex_lock(&s->lock);
    bool running = s->running && !s->stopping; /* only one of several callers stops it */
    if (running) s->stopping = true;
    s7_mutex_unlock(&s->lock);
    if (!running) return;
    s7_thread_join(s->accept_thread);
    s7_net_close(s->listener);
    s->listener = S7_NO_SOCKET;
    s7_mutex_lock(&s->lock);
    s->running = false;
    s7_mutex_unlock(&s->lock);
    emit(s, S7_EVC_SERVER_STOPPED, 0);
}
