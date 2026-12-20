/* Partner connections over ISO-on-TCP: python-snap7's Partner on the codecs of partner.c. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "s7/partner_io.h"

#include <stdlib.h>
#include <string.h>

#include "buffer.h"
#include "iso_io.h"
#include "net.h"
#include "thread.h"

#define POLL_MS 100

typedef struct {
    bool running; /* a thread was started and not joined */
    bool done;
    s7_thread thread;
    s7_status result;
} async_op;

struct s7_partner {
    bool active;
    s7_partner_options options;
    s7_mutex lock;    /* state below */
    s7_mutex io_lock; /* one exchange on the socket at a time */
    bool running, stopping, connected;
    s7_socket socket, listener;
    bool accepting;
    uint16_t bound_port;
    s7_thread accept_thread;
    uint16_t pdu_length;
    uint16_t pdu_ref;
    uint8_t du_ref;
    s7_bsend_receiver receiver;
    s7_partner_stats stats;
    s7_partner_recv_callback on_recv;
    void *recv_context;
    s7_partner_send_callback on_send;
    void *send_context;
    /* asynchronous send */
    async_op send_op;
    uint8_t *send_block;
    size_t send_size;
    uint32_t send_r_id;
    /* asynchronous receive */
    async_op recv_op;
    s7_partner_data recv_data;
};

void s7_partner_options_init(s7_partner_options *o) {
    o->port = 1102;
    o->local_tsap = 0x0100;
    o->remote_tsap = 0x0102;
    o->pdu_length = 480;
    o->timeout_ms = 5000;
}

void s7_partner_data_free(s7_partner_data *d) {
    if (!d) return;
    for (size_t i = 0; i < S7_USEND_MAX_ITEMS; i++) s7_bytes_free(&d->items[i]);
    d->count = 0;
}

s7_partner *s7_partner_new(bool active, const s7_partner_options *options) {
    s7_partner *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->active = active;
    if (options)
        p->options = *options;
    else
        s7_partner_options_init(&p->options);
    if (p->options.pdu_length < 240) p->options.pdu_length = 240;
    if (p->options.timeout_ms <= 0) p->options.timeout_ms = 5000;
    s7_mutex_init(&p->lock);
    s7_mutex_init(&p->io_lock);
    p->socket = S7_NO_SOCKET;
    p->listener = S7_NO_SOCKET;
    p->pdu_length = p->options.pdu_length;
    p->du_ref = 1;
    s7_bsend_receiver_init(&p->receiver, 1);
    return p;
}

void s7_partner_free(s7_partner *p) {
    if (!p) return;
    s7_partner_stop(p);
    s7_bsend_receiver_free(&p->receiver);
    s7_partner_data_free(&p->recv_data);
    free(p->send_block);
    s7_mutex_destroy(&p->io_lock);
    s7_mutex_destroy(&p->lock);
    free(p);
}

static bool flag(s7_partner *p, const bool *field) {
    s7_mutex_lock(&p->lock);
    bool v = *field;
    s7_mutex_unlock(&p->lock);
    return v;
}

s7_partner_status s7_partner_get_status(s7_partner *p) {
    if (!p) return S7_PARTNER_STOPPED;
    s7_mutex_lock(&p->lock);
    s7_partner_status st = p->connected ? S7_PARTNER_CONNECTED : p->running ? S7_PARTNER_RUNNING : S7_PARTNER_STOPPED;
    s7_mutex_unlock(&p->lock);
    return st;
}

uint16_t s7_partner_listen_port(s7_partner *p) { return p && !p->active ? p->bound_port : 0; }

uint16_t s7_partner_pdu_length(s7_partner *p) {
    if (!p) return 0;
    s7_mutex_lock(&p->lock);
    uint16_t n = p->pdu_length;
    s7_mutex_unlock(&p->lock);
    return n;
}

void s7_partner_get_stats(s7_partner *p, s7_partner_stats *stats) {
    if (!p || !stats) return;
    s7_mutex_lock(&p->lock);
    *stats = p->stats;
    s7_mutex_unlock(&p->lock);
}

void s7_partner_set_recv_callback(s7_partner *p, s7_partner_recv_callback callback, void *context) {
    if (!p) return;
    s7_mutex_lock(&p->lock);
    p->on_recv = callback;
    p->recv_context = context;
    s7_mutex_unlock(&p->lock);
}

void s7_partner_set_send_callback(s7_partner *p, s7_partner_send_callback callback, void *context) {
    if (!p) return;
    s7_mutex_lock(&p->lock);
    p->on_send = callback;
    p->send_context = context;
    s7_mutex_unlock(&p->lock);
}

static uint16_t next_pdu_ref(s7_partner *p) {
    p->pdu_ref = (uint16_t)(p->pdu_ref + 1);
    if (p->pdu_ref == 0) p->pdu_ref = 1;
    return p->pdu_ref;
}

/* ---- connecting ---- */

/* The active side: COTP connection request, then setup communication. */
static s7_status connect_active(s7_partner *p, const char *remote_ip) {
    int timeout = p->options.timeout_ms;
    s7_socket s;
    S7_TRY(s7_net_connect(remote_ip, p->options.port, timeout, &s));
    uint8_t remote[2] = {(uint8_t)(p->options.remote_tsap >> 8), (uint8_t)p->options.remote_tsap};
    s7_bytes cr = {NULL, 0}, tpdu = {NULL, 0}, request = {NULL, 0}, reply = {NULL, 0};
    s7_status st = s7_encode_cotp_cr(1, p->options.local_tsap, remote, 2, S7_TPDU_1024, NULL, &cr);
    if (st == S7_OK) st = s7_iso_send_tpdu(s, cr.data, cr.size, timeout);
    if (st == S7_OK) st = s7_iso_recv_tpdu(s, &tpdu, timeout);
    if (st == S7_OK) {
        uint16_t peer;
        size_t size;
        if (s7_decode_cotp_cc(tpdu.data, tpdu.size, &peer, &size) != S7_OK) st = S7_ERR_PROTOCOL;
    }
    const s7_setup setup = {1, 1, p->options.pdu_length};
    uint16_t ref = next_pdu_ref(p);
    if (st == S7_OK) st = s7_encode_setup_communication(ref, &setup, &request);
    if (st == S7_OK) st = s7_iso_send_pdu(s, request.data, request.size, timeout);
    if (st == S7_OK) st = s7_iso_recv_pdu(s, &reply, timeout);
    if (st == S7_OK) {
        s7_response response;
        s7_setup negotiated;
        if (s7_decode_response(reply.data, reply.size, &response) != S7_OK ||
            s7_decode_setup_communication(&response, ref, &negotiated) != S7_OK)
            st = S7_ERR_PROTOCOL;
        else
            p->pdu_length = negotiated.pdu_length;
    }
    s7_bytes_free(&cr);
    s7_bytes_free(&tpdu);
    s7_bytes_free(&request);
    s7_bytes_free(&reply);
    if (st != S7_OK) {
        s7_net_close(s);
        return st;
    }
    s7_mutex_lock(&p->lock);
    p->socket = s;
    p->connected = true;
    s7_mutex_unlock(&p->lock);
    return S7_OK;
}

static uint16_t be16(const uint8_t *d) { return (uint16_t)(d[0] << 8 | d[1]); }

/* The passive side: answer the connection request with a confirmation (TPDU size 1024, the requester's
   reference echoed), then the setup communication with the smaller PDU size. */
static s7_status accept_peer(s7_partner *p, s7_socket s) {
    int timeout = p->options.timeout_ms;
    s7_bytes cr = {NULL, 0}, setup = {NULL, 0}, reply = {NULL, 0};
    s7_status st = s7_iso_recv_tpdu(s, &cr, timeout);
    if (st == S7_OK && (cr.size < 7 || cr.data[1] != 0xE0)) st = S7_ERR_PROTOCOL;
    if (st == S7_OK) {
        uint16_t peer = be16(cr.data + 4); /* the requester's source reference */
        const uint8_t cc[] = {9, 0xD0, (uint8_t)(peer >> 8), (uint8_t)peer, 0x00, 0x01, 0x00, 0xC0, 0x01, 0x0A};
        st = s7_iso_send_tpdu(s, cc, sizeof cc, timeout);
    }
    if (st == S7_OK) st = s7_iso_recv_pdu(s, &setup, timeout);
    uint16_t negotiated = p->options.pdu_length;
    if (st == S7_OK) {
        s7_job job;
        if (s7_decode_job(setup.data, setup.size, &job) != S7_OK || job.parameters_size < 8 || job.parameters[0] != 0xF0)
            st = S7_ERR_PROTOCOL;
        else {
            uint16_t requested = be16(job.parameters + 6);
            if (requested < negotiated) negotiated = requested;
            const uint8_t params[8] = {0xF0, 0x00, 0x00, 0x01, 0x00, 0x01, (uint8_t)(negotiated >> 8), (uint8_t)negotiated};
            st = s7_encode_ack_data(job.reference, params, sizeof params, NULL, 0, &reply);
            if (st == S7_OK) st = s7_iso_send_pdu(s, reply.data, reply.size, timeout);
        }
    }
    s7_bytes_free(&cr);
    s7_bytes_free(&setup);
    s7_bytes_free(&reply);
    if (st != S7_OK) return st;
    s7_mutex_lock(&p->lock);
    p->pdu_length = negotiated;
    p->socket = s;
    p->connected = true;
    s7_mutex_unlock(&p->lock);
    return S7_OK;
}

static void accept_loop(void *argument) {
    s7_partner *p = argument;
    while (!flag(p, &p->stopping)) {
        s7_socket s;
        if (s7_net_accept(p->listener, POLL_MS, &s) != S7_OK) continue;
        if (accept_peer(p, s) == S7_OK) break;
        s7_net_close(s);
    }
}

s7_status s7_partner_start(s7_partner *p, const char *local_ip, const char *remote_ip) {
    if (!p) return S7_ERR_ARGUMENT;
    if (flag(p, &p->running)) return S7_ERR_BUSY;
    s7_mutex_lock(&p->lock);
    p->stopping = false;
    p->pdu_length = p->options.pdu_length;
    s7_mutex_unlock(&p->lock);
    if (p->active) {
        if (!remote_ip || !*remote_ip) return S7_ERR_ARGUMENT;
        S7_TRY(connect_active(p, remote_ip));
    } else {
        uint16_t bound = 0;
        S7_TRY(s7_net_listen(local_ip && *local_ip ? local_ip : "0.0.0.0", p->options.port, &p->listener, &bound));
        p->bound_port = bound;
        if (!s7_thread_start(&p->accept_thread, accept_loop, p)) {
            s7_net_close(p->listener);
            p->listener = S7_NO_SOCKET;
            return S7_ERR_NO_MEMORY;
        }
        p->accepting = true;
    }
    s7_mutex_lock(&p->lock);
    p->running = true;
    s7_mutex_unlock(&p->lock);
    return S7_OK;
}

s7_status s7_partner_wait_connected(s7_partner *p, int timeout_ms) {
    if (!p) return S7_ERR_ARGUMENT;
    uint64_t deadline = s7_now_ms() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        s7_partner_status st = s7_partner_get_status(p);
        if (st == S7_PARTNER_CONNECTED) return S7_OK;
        if (st == S7_PARTNER_STOPPED) return S7_ERR_NOT_CONNECTED;
        if (s7_now_ms() >= deadline) return S7_ERR_TIMEOUT;
        s7_sleep_ms(5);
    }
}

static void join_op(async_op *op) {
    if (op->running) {
        s7_thread_join(op->thread);
        op->running = false;
    }
}

void s7_partner_stop(s7_partner *p) {
    if (!p) return;
    s7_mutex_lock(&p->lock);
    p->stopping = true;
    s7_mutex_unlock(&p->lock);
    join_op(&p->send_op);
    join_op(&p->recv_op);
    if (p->accepting) {
        s7_thread_join(p->accept_thread);
        p->accepting = false;
    }
    if (p->listener != S7_NO_SOCKET) s7_net_close(p->listener);
    p->listener = S7_NO_SOCKET;
    s7_mutex_lock(&p->io_lock);
    s7_mutex_lock(&p->lock);
    if (p->socket != S7_NO_SOCKET) s7_net_close(p->socket);
    p->socket = S7_NO_SOCKET;
    p->connected = false;
    p->running = false;
    s7_mutex_unlock(&p->lock);
    s7_mutex_unlock(&p->io_lock);
    s7_bsend_receiver_free(&p->receiver);
    s7_bsend_receiver_init(&p->receiver, 1);
}

/* ---- sending and receiving ---- */

static s7_socket connected_socket(s7_partner *p) {
    s7_mutex_lock(&p->lock);
    s7_socket s = p->connected ? p->socket : S7_NO_SOCKET;
    s7_mutex_unlock(&p->lock);
    return s;
}

/* A broken stream ends the connection. */
static s7_status lost(s7_partner *p, s7_status st) {
    if (st == S7_ERR_IO || st == S7_ERR_CLOSED || st == S7_ERR_PROTOCOL || st == S7_ERR_TIMEOUT) {
        s7_mutex_lock(&p->lock);
        if (p->socket != S7_NO_SOCKET) s7_net_close(p->socket);
        p->socket = S7_NO_SOCKET;
        p->connected = false;
        s7_mutex_unlock(&p->lock);
    }
    return st;
}

static void count_send(s7_partner *p, s7_status st, size_t bytes, uint64_t started) {
    s7_mutex_lock(&p->lock);
    if (st == S7_OK) {
        p->stats.bytes_sent += bytes;
        p->stats.last_send_ms = (uint32_t)(s7_now_ms() - started);
    } else {
        p->stats.send_errors++;
    }
    s7_mutex_unlock(&p->lock);
}

/* Wait for the acknowledgement of a data unit; one frame that is not an acknowledgement is skipped,
   as python-snap7 does. */
static s7_status await_ack(s7_partner *p, s7_socket s, uint16_t pdu_ref, uint8_t *sequence) {
    for (int attempt = 0; attempt < 2; attempt++) {
        s7_bytes frame;
        S7_TRY(s7_iso_recv_pdu(s, &frame, p->options.timeout_ms));
        s7_partner_ack ack;
        s7_status st = s7_decode_partner_ack(frame.data, frame.size, &ack);
        s7_bytes_free(&frame);
        if (st != S7_OK) continue;
        if (ack.error_code) return S7_ERR_PLC;
        if (ack.pdu_ref != pdu_ref) return S7_ERR_PROTOCOL;
        *sequence = ack.sequence;
        return S7_OK;
    }
    return S7_ERR_PROTOCOL;
}

static s7_status b_send_locked(s7_partner *p, s7_socket s, uint32_t r_id, const uint8_t *data, size_t size) {
    p->du_ref = (uint8_t)(p->du_ref + 1);
    if (p->du_ref == 0) p->du_ref = 1;
    size_t first = s7_bsend_first_capacity(p->pdu_length), rest = s7_bsend_rest_capacity(p->pdu_length);
    if (first == 0 || rest == 0) return S7_ERR_PROTOCOL;
    size_t offset = 0;
    uint8_t sequence = 0;
    bool first_unit = true;
    for (;;) {
        size_t capacity = first_unit ? first : rest;
        size_t n = size - offset <= capacity ? size - offset : capacity;
        bool last = offset + n == size;
        s7_bsend_unit unit = {next_pdu_ref(p), sequence, p->du_ref, last, r_id, first_unit, (uint16_t)size,
                              data ? data + offset : NULL, n};
        s7_bytes frame;
        S7_TRY(s7_encode_bsend(&unit, &frame));
        s7_status st = s7_iso_send_pdu(s, frame.data, frame.size, p->options.timeout_ms);
        s7_bytes_free(&frame);
        if (st == S7_OK) st = await_ack(p, s, unit.pdu_ref, &sequence);
        if (st != S7_OK) return lost(p, st);
        offset += n;
        first_unit = false;
        if (last) return S7_OK;
    }
}

s7_status s7_partner_b_send(s7_partner *p, uint32_t r_id, const uint8_t *data, size_t size) {
    if (!p || (size && !data)) return S7_ERR_ARGUMENT;
    if (size > S7_BSEND_MAX_BLOCK) {
        count_send(p, S7_ERR_RANGE, 0, 0);
        return S7_ERR_RANGE;
    }
    uint64_t started = s7_now_ms();
    s7_mutex_lock(&p->io_lock);
    s7_socket s = connected_socket(p);
    s7_status st = s == S7_NO_SOCKET ? S7_ERR_NOT_CONNECTED : b_send_locked(p, s, r_id, data, size);
    s7_mutex_unlock(&p->io_lock);
    count_send(p, st, size, started);
    return st;
}

s7_status s7_partner_u_send(s7_partner *p, uint32_t r_id, const uint8_t *const *items, const size_t *sizes,
                            size_t count) {
    if (!p || !items || !sizes || count < 1 || count > S7_USEND_MAX_ITEMS) return S7_ERR_ARGUMENT;
    size_t total = 0, bytes = 0;
    for (size_t i = 0; i < count; i++) {
        if (sizes[i] && !items[i]) return S7_ERR_ARGUMENT;
        size_t n = sizes[i] + (i ? 4 : 0);
        total += n + n % 2;
        bytes += sizes[i];
    }
    uint64_t started = s7_now_ms();
    s7_mutex_lock(&p->io_lock);
    s7_socket s = connected_socket(p);
    s7_status st = S7_OK;
    if (total > (size_t)p->pdu_length - 28)
        st = S7_ERR_RANGE;
    else if (s == S7_NO_SOCKET)
        st = S7_ERR_NOT_CONNECTED;
    if (st == S7_OK) {
        s7_usend_frame frame;
        memset(&frame, 0, sizeof frame);
        frame.pdu_ref = next_pdu_ref(p);
        frame.r_id = r_id;
        frame.count = count;
        for (size_t i = 0; i < count; i++) {
            frame.items[i] = items[i];
            frame.sizes[i] = sizes[i];
        }
        s7_bytes pdu;
        st = s7_encode_usend(&frame, &pdu);
        if (st == S7_OK) {
            st = lost(p, s7_iso_send_pdu(s, pdu.data, pdu.size, p->options.timeout_ms));
            s7_bytes_free(&pdu);
        }
    }
    s7_mutex_unlock(&p->io_lock);
    count_send(p, st, bytes, started);
    return st;
}

static s7_status copy_bytes(const uint8_t *data, size_t size, s7_bytes *out) {
    out->data = malloc(size ? size : 1);
    if (!out->data) return S7_ERR_NO_MEMORY;
    if (size) memcpy(out->data, data, size);
    out->size = size;
    return S7_OK;
}

/* Receive one block or USEND frame: the first frame within first_timeout_ms, the following data units of a
   block within the partner's timeout. Holds the I/O lock. */
static s7_status b_recv_locked(s7_partner *p, s7_socket s, int first_timeout_ms, s7_partner_data *out) {
    S7_TRY(s7_net_wait_readable(s, first_timeout_ms));
    for (;;) {
        s7_bytes frame;
        s7_status st = s7_iso_recv_pdu(s, &frame, p->options.timeout_ms);
        if (st != S7_OK) return lost(p, st);
        s7_bsend_unit unit;
        s7_usend_frame usend;
        if (s7_decode_bsend(frame.data, frame.size, &unit) == S7_OK) {
            uint8_t ack_sequence = 0;
            s7_bsend_progress progress;
            st = s7_bsend_receiver_feed(&p->receiver, &unit, &ack_sequence, &progress);
            uint32_t r_id = unit.r_id;
            uint16_t pdu_ref = unit.pdu_ref;
            s7_bytes_free(&frame);
            if (st != S7_OK) {
                /* python-snap7 drops a bad block without acknowledging it */
                s7_bsend_receiver_free(&p->receiver);
                s7_bsend_receiver_init(&p->receiver, p->receiver.counter);
                return lost(p, S7_ERR_PROTOCOL);
            }
            s7_partner_ack ack = {pdu_ref, ack_sequence, 0};
            s7_bytes reply;
            S7_TRY(s7_encode_partner_ack(&ack, &reply));
            st = s7_iso_send_pdu(s, reply.data, reply.size, p->options.timeout_ms);
            s7_bytes_free(&reply);
            if (st != S7_OK) return lost(p, st);
            if (progress == S7_BSEND_BLOCK) {
                memset(out, 0, sizeof *out);
                out->r_id = r_id;
                return s7_bsend_receiver_take(&p->receiver, &out->items[0]);
            }
            continue;
        }
        if (s7_decode_usend(frame.data, frame.size, &usend) == S7_OK) {
            if (p->receiver.fragmented) {
                s7_bytes_free(&frame);
                return lost(p, S7_ERR_PROTOCOL);
            }
            memset(out, 0, sizeof *out);
            out->count = usend.count;
            out->r_id = usend.r_id;
            for (size_t i = 0; st == S7_OK && i < usend.count; i++) st = copy_bytes(usend.items[i], usend.sizes[i], &out->items[i]);
            s7_bytes_free(&frame);
            if (st != S7_OK) s7_partner_data_free(out);
            return st;
        }
        s7_bytes_free(&frame);
        return lost(p, S7_ERR_PROTOCOL);
    }
}

static void count_recv(s7_partner *p, s7_status st, const s7_partner_data *d, uint64_t started) {
    s7_mutex_lock(&p->lock);
    if (st == S7_OK) {
        size_t n = d->count ? d->count : 1;
        for (size_t i = 0; i < n; i++) p->stats.bytes_received += d->items[i].size;
        p->stats.last_receive_ms = (uint32_t)(s7_now_ms() - started);
    } else if (st != S7_ERR_TIMEOUT) {
        p->stats.receive_errors++;
    }
    s7_mutex_unlock(&p->lock);
}

s7_status s7_partner_b_recv(s7_partner *p, int timeout_ms, s7_partner_data *data) {
    if (!p || !data) return S7_ERR_ARGUMENT;
    memset(data, 0, sizeof *data);
    uint64_t started = s7_now_ms();
    s7_mutex_lock(&p->io_lock);
    s7_socket s = connected_socket(p);
    s7_status st = s == S7_NO_SOCKET ? S7_ERR_NOT_CONNECTED : b_recv_locked(p, s, timeout_ms, data);
    s7_mutex_unlock(&p->io_lock);
    count_recv(p, st, data, started);
    return st;
}

/* ---- asynchronous operations ---- */

static bool op_busy(s7_partner *p, async_op *op) {
    s7_mutex_lock(&p->lock);
    bool busy = op->running && !op->done;
    s7_mutex_unlock(&p->lock);
    return busy;
}

static void finish(s7_partner *p, async_op *op, s7_status result) {
    s7_mutex_lock(&p->lock);
    op->result = result;
    op->done = true;
    s7_mutex_unlock(&p->lock);
}

static void send_worker(void *argument) {
    s7_partner *p = argument;
    s7_status st = s7_partner_b_send(p, p->send_r_id, p->send_block, p->send_size);
    s7_mutex_lock(&p->lock);
    s7_partner_send_callback callback = p->on_send;
    void *context = p->send_context;
    s7_mutex_unlock(&p->lock);
    if (callback) callback(context, st);
    finish(p, &p->send_op, st);
}

s7_status s7_partner_as_b_send(s7_partner *p, uint32_t r_id, const uint8_t *data, size_t size) {
    if (!p || (size && !data)) return S7_ERR_ARGUMENT;
    if (op_busy(p, &p->send_op)) return S7_ERR_BUSY;
    join_op(&p->send_op);
    if (connected_socket(p) == S7_NO_SOCKET) return S7_ERR_NOT_CONNECTED;
    free(p->send_block);
    p->send_block = malloc(size ? size : 1);
    if (!p->send_block) return S7_ERR_NO_MEMORY;
    if (size) memcpy(p->send_block, data, size);
    p->send_size = size;
    p->send_r_id = r_id;
    p->send_op.done = false;
    p->send_op.result = S7_ERR_BUSY;
    if (!s7_thread_start(&p->send_op.thread, send_worker, p)) return S7_ERR_NO_MEMORY;
    p->send_op.running = true;
    return S7_OK;
}

static s7_status op_result(s7_partner *p, async_op *op) {
    s7_mutex_lock(&p->lock);
    s7_status st = !op->running ? S7_ERR_ARGUMENT : op->done ? op->result : S7_ERR_BUSY;
    s7_mutex_unlock(&p->lock);
    if (st != S7_ERR_BUSY && st != S7_ERR_ARGUMENT) join_op(op);
    return st;
}

static s7_status wait_op(s7_partner *p, async_op *op, int timeout_ms) {
    uint64_t deadline = s7_now_ms() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        s7_status st = op_result(p, op);
        if (st != S7_ERR_BUSY) return st;
        if (timeout_ms >= 0 && s7_now_ms() >= deadline) return S7_ERR_TIMEOUT;
        s7_sleep_ms(2);
    }
}

s7_status s7_partner_check_as_b_send(s7_partner *p) { return p ? op_result(p, &p->send_op) : S7_ERR_ARGUMENT; }
s7_status s7_partner_wait_as_b_send(s7_partner *p, int timeout_ms) {
    return p ? wait_op(p, &p->send_op, timeout_ms) : S7_ERR_ARGUMENT;
}

static void recv_worker(void *argument) {
    s7_partner *p = argument;
    s7_status st = S7_ERR_NOT_CONNECTED;
    s7_partner_data data;
    memset(&data, 0, sizeof data);
    while (!flag(p, &p->stopping)) {
        /* short waits release the I/O lock so sends can go between them */
        st = s7_partner_b_recv(p, POLL_MS, &data);
        if (st != S7_ERR_TIMEOUT) break;
    }
    if (st == S7_OK) {
        s7_mutex_lock(&p->lock);
        s7_partner_recv_callback callback = p->on_recv;
        void *context = p->recv_context;
        s7_mutex_unlock(&p->lock);
        if (callback) callback(context, &data);
    }
    s7_mutex_lock(&p->lock);
    s7_partner_data_free(&p->recv_data);
    p->recv_data = data;
    s7_mutex_unlock(&p->lock);
    finish(p, &p->recv_op, st == S7_ERR_TIMEOUT ? S7_ERR_NOT_CONNECTED : st);
}

s7_status s7_partner_as_b_recv(s7_partner *p) {
    if (!p) return S7_ERR_ARGUMENT;
    if (op_busy(p, &p->recv_op)) return S7_ERR_BUSY;
    join_op(&p->recv_op);
    if (!flag(p, &p->running)) return S7_ERR_NOT_CONNECTED;
    p->recv_op.done = false;
    p->recv_op.result = S7_ERR_BUSY;
    if (!s7_thread_start(&p->recv_op.thread, recv_worker, p)) return S7_ERR_NO_MEMORY;
    p->recv_op.running = true;
    return S7_OK;
}

static s7_status take_recv(s7_partner *p, s7_status st, s7_partner_data *data) {
    if (data) memset(data, 0, sizeof *data);
    if (st == S7_OK && data) {
        s7_mutex_lock(&p->lock);
        *data = p->recv_data;
        memset(&p->recv_data, 0, sizeof p->recv_data);
        s7_mutex_unlock(&p->lock);
    }
    return st;
}

s7_status s7_partner_check_as_b_recv(s7_partner *p, s7_partner_data *data) {
    if (!p) return S7_ERR_ARGUMENT;
    return take_recv(p, op_result(p, &p->recv_op), data);
}

s7_status s7_partner_wait_as_b_recv(s7_partner *p, int timeout_ms, s7_partner_data *data) {
    if (!p) return S7_ERR_ARGUMENT;
    return take_recv(p, wait_op(p, &p->recv_op, timeout_ms), data);
}
