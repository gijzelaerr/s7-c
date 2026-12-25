#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
/* The classic S7 client: python-snap7's Client (snap7/client.py) on the codecs of this library. */
#include "s7/client.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "buffer.h"
#include "iso_io.h"
#include "net.h"
#include "s7/optimizer.h"
#include "thread.h"

#ifdef _MSC_VER
#define S7_THREAD_LOCAL __declspec(thread)
#else
#define S7_THREAD_LOCAL _Thread_local
#endif

#define MAX_VARS 20u
#define MULTI_READ_MAX_GAP 5u
#define FRAGMENT_LIMIT 1000u
#define DEFAULT_PDU 960u
#define DEFAULT_PARALLEL 8u
#define MAX_PARALLEL 64u
#define STALE_LIMIT 3u

/* The arguments of an asynchronous job: whatever its synchronous function takes. */
typedef struct job_args {
    s7_area area;
    uint16_t db;
    uint32_t start;
    s7_word_length wl;
    uint32_t count;
    uint8_t *out;
    const uint8_t *in;
    size_t size;
    uint8_t filler;
    uint16_t id, index;
    s7_block_type type;
    s7_bytes *bytes;
    uint16_t **ids;
    s7_block_entry **entries;
    size_t *found;
} job_args;

typedef s7_status (*job_fn)(s7_client *c, const job_args *a);

typedef struct client_job {
    bool started; /* a job was started and its result not collected */
    bool done;
    s7_status result;
    s7_client_op op;
    job_fn run;
    job_args args;
    s7_thread thread;
} client_job;

struct s7_client {
    s7_socket socket;
    bool connected;
    uint16_t pdu_length;
    size_t parallel; /* read requests the PLC takes at once */
    uint16_t reference;
    uint16_t last_plc_error;
    int timeout_ms;
    int exec_time_ms;
    s7_mutex lock; /* job, on_done, done_context */
    client_job job;
    s7_client_completion on_done;
    void *done_context;
};

/* The client whose job this thread runs, so that a job's own requests pass the busy check. */
static S7_THREAD_LOCAL s7_client *job_owner;

void s7_connect_options_init(s7_connect_options *o) {
    memset(o, 0, sizeof *o);
    o->port = 102;
    o->slot = 2;
    o->connection_type = S7_CONNECTION_PG;
    o->local_tsap = 0x0100;
    o->pdu_request = DEFAULT_PDU;
    o->max_parallel = DEFAULT_PARALLEL;
    o->timeout_ms = 5000;
}

s7_client *s7_client_new(void) {
    s7_client *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->socket = S7_NO_SOCKET;
    c->timeout_ms = 5000;
    s7_mutex_init(&c->lock);
    return c;
}

void s7_client_free(s7_client *c) {
    if (!c) return;
    s7_client_wait_as_completion(c, -1);
    s7_client_disconnect(c);
    s7_mutex_destroy(&c->lock);
    free(c);
}

static bool busy(s7_client *c);

void s7_client_disconnect(s7_client *c) {
    if (!c) return;
    while (busy(c)) s7_sleep_ms(1); /* a running job keeps the connection until it completes */
    if (c->socket != S7_NO_SOCKET) s7_net_close(c->socket);
    c->socket = S7_NO_SOCKET;
    c->connected = false;
    c->pdu_length = 0;
}

bool s7_client_connected(const s7_client *c) { return c && c->connected; }
uint16_t s7_client_pdu_length(const s7_client *c) { return c ? c->pdu_length : 0; }
uint16_t s7_client_last_plc_error(const s7_client *c) { return c ? c->last_plc_error : 0; }
void s7_client_set_timeout(s7_client *c, int timeout_ms) {
    if (c && timeout_ms > 0) c->timeout_ms = timeout_ms;
}

/* ---- ISO transport ---- */

static s7_status send_tpdu(s7_client *c, const uint8_t *tpdu, size_t size) {
    return s7_iso_send_tpdu(c->socket, tpdu, size, c->timeout_ms);
}

/* True while a job runs on another thread than this one: the connection is the job's. */
static bool busy(s7_client *c) {
    if (job_owner == c) return false;
    s7_mutex_lock(&c->lock);
    bool running = c->job.started && !c->job.done;
    s7_mutex_unlock(&c->lock);
    return running;
}

/* Every public function that talks to the PLC starts with this. */
#define GUARD(c)                                                                                                       \
    do {                                                                                                               \
        if ((c) && busy(c)) return S7_ERR_BUSY;                                                                        \
    } while (0)

static s7_status send_pdu(s7_client *c, const uint8_t *pdu, size_t size) {
    return s7_iso_send_pdu(c->socket, pdu, size, c->timeout_ms);
}

static int elapsed_ms(uint64_t since) {
    uint64_t ms = s7_now_ms() - since;
    return ms > (uint64_t)INT32_MAX ? INT32_MAX : (int)ms;
}

static s7_status receive_pdu(s7_client *c, s7_bytes *pdu) { return s7_iso_recv_pdu(c->socket, pdu, c->timeout_ms); }

/* An I/O failure leaves the connection in an unknown state: close it. */
static s7_status io_failed(s7_client *c, s7_status st) {
    if (st == S7_ERR_IO || st == S7_ERR_TIMEOUT || st == S7_ERR_CLOSED || st == S7_ERR_PROTOCOL) s7_client_disconnect(c);
    return st;
}

static uint16_t next_reference(s7_client *c) {
    c->reference = (uint16_t)(c->reference + 1);
    if (c->reference == 0) c->reference = 1;
    return c->reference;
}

/* Send a request and receive the PDU that answers it, skipping up to three stale replies (another reference), as
   python-snap7 does. */
static s7_status exchange(s7_client *c, const s7_bytes *request, s7_bytes *reply) {
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    s7_status st = send_pdu(c, request->data, request->size);
    uint16_t want, got;
    bool stale = true;
    for (int attempt = 0; st == S7_OK && stale && attempt < 4; attempt++) {
        if (attempt > 0) s7_bytes_free(reply);
        st = receive_pdu(c, reply);
        stale = st == S7_OK && s7_pdu_reference(request->data, request->size, &want) == S7_OK &&
                s7_pdu_reference(reply->data, reply->size, &got) == S7_OK && got != want;
    }
    return io_failed(c, st);
}

/* Exchange an ACK_DATA request and decode the response. reply keeps the bytes the response points into. */
static s7_status exchange_response(s7_client *c, const s7_bytes *request, s7_bytes *reply, s7_response *response) {
    S7_TRY(exchange(c, request, reply));
    s7_status st = s7_decode_response(reply->data, reply->size, response);
    if (st != S7_OK) {
        s7_bytes_free(reply);
        return io_failed(c, S7_ERR_PROTOCOL);
    }
    if (response->error_class || response->error_code)
        c->last_plc_error = (uint16_t)(response->error_class << 8 | response->error_code);
    return S7_OK;
}

static s7_status consume(s7_client *c, s7_status st) {
    /* A malformed or mismatched reply means the stream is out of step. */
    if (st == S7_ERR_MALFORMED || st == S7_ERR_TRUNCATED || st == S7_ERR_PROTOCOL) return io_failed(c, S7_ERR_PROTOCOL);
    return st;
}

s7_status s7_client_connect(s7_client *c, const s7_connect_options *o) {
    if (!c || !o || !o->host) return S7_ERR_ARGUMENT;
    if (busy(c)) return S7_ERR_BUSY;
    if (o->rack > 7 || o->slot > 31 || o->timeout_ms <= 0) return S7_ERR_ARGUMENT;
    s7_client_disconnect(c);
    c->timeout_ms = o->timeout_ms;
    c->last_plc_error = 0;
    S7_TRY(s7_net_connect(o->host, o->port, o->timeout_ms, &c->socket));
    uint16_t remote = o->remote_tsap ? o->remote_tsap : s7_rack_slot_tsap(o->connection_type, o->rack, o->slot);
    uint8_t remote_bytes[2] = {(uint8_t)(remote >> 8), (uint8_t)remote};
    s7_bytes cr, tpdu = {NULL, 0};
    s7_status st = s7_encode_cotp_cr(1, o->local_tsap, remote_bytes, 2, S7_TPDU_1024, o->route, &cr);
    if (st == S7_OK) {
        st = send_tpdu(c, cr.data, cr.size);
        s7_bytes_free(&cr);
    }
    if (st == S7_OK) st = s7_iso_recv_tpdu(c->socket, &tpdu, c->timeout_ms);
    if (st == S7_OK) {
        uint16_t peer;
        size_t tpdu_size = 1024;
        if (s7_decode_cotp_cc(tpdu.data, tpdu.size, &peer, &tpdu_size) != S7_OK) st = S7_ERR_PROTOCOL;
    }
    s7_bytes_free(&tpdu);
    if (st != S7_OK) {
        s7_client_disconnect(c);
        return st;
    }
    c->connected = true;
    c->reference = 0;
    unsigned parallel = o->max_parallel ? o->max_parallel : DEFAULT_PARALLEL;
    if (parallel > MAX_PARALLEL) parallel = MAX_PARALLEL;
    s7_setup setup = {(uint16_t)parallel, (uint16_t)parallel, o->pdu_request ? o->pdu_request : DEFAULT_PDU};
    s7_bytes request, reply;
    uint16_t ref = next_reference(c);
    st = s7_encode_setup_communication(ref, &setup, &request);
    if (st != S7_OK) {
        s7_client_disconnect(c);
        return st;
    }
    s7_response response;
    st = exchange_response(c, &request, &reply, &response);
    s7_bytes_free(&request);
    if (st == S7_OK) {
        s7_setup negotiated;
        st = s7_decode_setup_communication(&response, ref, &negotiated);
        if (st == S7_OK) {
            c->pdu_length = negotiated.pdu_length;
            if (negotiated.max_amq_caller < parallel) parallel = negotiated.max_amq_caller;
            if (negotiated.max_amq_callee < parallel) parallel = negotiated.max_amq_callee;
            c->parallel = parallel ? parallel : 1;
        }
        s7_bytes_free(&reply);
    }
    if (st != S7_OK) {
        s7_client_disconnect(c);
        return st == S7_ERR_PLC ? st : (st == S7_ERR_MALFORMED || st == S7_ERR_TRUNCATED ? S7_ERR_PROTOCOL : st);
    }
    return S7_OK;
}

s7_status s7_client_exchange(s7_client *c, const uint8_t *pdu, size_t size, s7_bytes *reply) {
    GUARD(c);
    if (!c || !reply || (size && !pdu)) return S7_ERR_ARGUMENT;
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    s7_status st = send_pdu(c, pdu, size);
    if (st == S7_OK) st = receive_pdu(c, reply);
    return io_failed(c, st);
}

/* ---- memory ---- */

/* Read requests of one operation: build() encodes request i, handle() takes the response to it. */
typedef struct read_jobs {
    s7_status (*build)(const s7_client *c, void *context, size_t i, uint16_t reference, s7_bytes *request);
    s7_status (*handle)(s7_client *c, void *context, size_t i, uint16_t reference, const s7_response *response);
    void *context;
    size_t count;
} read_jobs;

typedef struct pending_read {
    uint16_t reference;
    size_t index;
} pending_read;

static s7_status run_reads_in_turn(s7_client *c, const read_jobs *jobs) {
    for (size_t i = 0; i < jobs->count; i++) {
        s7_bytes request, reply;
        uint16_t ref = next_reference(c);
        S7_TRY(jobs->build(c, jobs->context, i, ref, &request));
        s7_response response;
        s7_status st = exchange_response(c, &request, &reply, &response);
        s7_bytes_free(&request);
        if (st != S7_OK) return st;
        st = jobs->handle(c, jobs->context, i, ref, &response);
        s7_bytes_free(&reply);
        S7_TRY(consume(c, st));
    }
    return S7_OK;
}

/* Send read requests, as many on their way at once as the PLC agreed to; handle() may see the replies out of order.
   After a refusal nothing more is sent, but the replies still on their way are read, so that the connection stays
   usable; the refusal of the earliest request is returned. */
static s7_status run_reads(s7_client *c, const read_jobs *jobs) {
    if (jobs->count <= 1 || c->parallel <= 1) return run_reads_in_turn(c, jobs);
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    pending_read pending[MAX_PARALLEL];
    size_t waiting = 0, next = 0, failed = 0, stale = 0;
    uint16_t failed_code = 0;
    s7_status failure = S7_OK;
    for (;;) {
        s7_bytes burst[MAX_PARALLEL];
        size_t sending = 0;
        s7_status st = S7_OK;
        while (failure == S7_OK && next < jobs->count && waiting < c->parallel) {
            uint16_t ref = next_reference(c);
            failure = jobs->build(c, jobs->context, next, ref, &burst[sending]);
            failed = next;
            if (failure != S7_OK) break;
            sending++;
            pending[waiting++] = (pending_read){ref, next++};
        }
        if (sending > 0) st = s7_iso_send_pdus(c->socket, burst, sending, c->timeout_ms);
        for (size_t i = 0; i < sending; i++) s7_bytes_free(&burst[i]);
        if (st != S7_OK) return io_failed(c, st);
        if (waiting == 0) break;
        s7_bytes reply;
        st = receive_pdu(c, &reply);
        if (st != S7_OK) return io_failed(c, st);
        uint16_t got;
        size_t p = waiting;
        if (s7_pdu_reference(reply.data, reply.size, &got) == S7_OK)
            for (p = 0; p < waiting && pending[p].reference != got;) p++;
        if (p == waiting) {
            s7_bytes_free(&reply);
            if (++stale > STALE_LIMIT) return io_failed(c, S7_ERR_PROTOCOL);
            continue;
        }
        stale = 0;
        pending_read answered = pending[p];
        pending[p] = pending[--waiting];
        s7_response response;
        st = s7_decode_response(reply.data, reply.size, &response);
        if (st == S7_OK) {
            if (response.error_class || response.error_code)
                c->last_plc_error = (uint16_t)(response.error_class << 8 | response.error_code);
            st = jobs->handle(c, jobs->context, answered.index, answered.reference, &response);
        } else {
            st = S7_ERR_PROTOCOL;
        }
        s7_bytes_free(&reply);
        S7_TRY(st == S7_ERR_PLC ? S7_OK : consume(c, st));
        if (st == S7_ERR_PLC && (failure == S7_OK || answered.index < failed)) {
            failure = st;
            failed = answered.index;
            failed_code = c->last_plc_error;
        }
    }
    if (failure == S7_ERR_PLC) c->last_plc_error = failed_code;
    return failure;
}

typedef struct chunked_read {
    s7_area area;
    uint16_t db;
    uint32_t start;
    s7_word_length wl;
    uint32_t count, max_chunk, step;
    uint8_t *out;
} chunked_read;

static uint32_t chunk_count(const chunked_read *r, size_t i) {
    uint32_t left = r->count - (uint32_t)i * r->max_chunk;
    return left < r->max_chunk ? left : r->max_chunk;
}

static s7_status build_area_read(const s7_client *c, void *context, size_t i, uint16_t ref, s7_bytes *request) {
    (void)c;
    const chunked_read *r = context;
    return s7_encode_read_wl(ref, r->area, r->db, r->start + (uint32_t)i * r->max_chunk * r->step, r->wl,
                             chunk_count(r, i), request);
}

static s7_status handle_area_read(s7_client *c, void *context, size_t i, uint16_t ref, const s7_response *response) {
    const chunked_read *r = context;
    const uint8_t *payload;
    size_t size;
    uint8_t code;
    s7_status st = s7_decode_read_wl(response, ref, r->wl, chunk_count(r, i), &payload, &size, &code);
    if (st == S7_OK && size > 0) memcpy(r->out + i * r->max_chunk * s7_word_length_size(r->wl), payload, size);
    if (st == S7_ERR_PLC && code != 0xff) c->last_plc_error = code;
    return st;
}

static s7_status write_chunk(s7_client *c, s7_area area, uint16_t db, uint32_t start, s7_word_length wl,
                             const uint8_t *data, size_t size) {
    s7_bytes request, reply;
    uint16_t ref = next_reference(c);
    S7_TRY(s7_encode_write_wl(ref, area, db, start, wl, data, size, &request));
    s7_response response;
    s7_status st = exchange_response(c, &request, &reply, &response);
    s7_bytes_free(&request);
    if (st != S7_OK) return st;
    uint8_t code = 0xff;
    st = s7_decode_write(&response, ref, &code);
    if (st == S7_ERR_PLC && code != 0xff && !(response.error_class || response.error_code)) c->last_plc_error = code;
    s7_bytes_free(&reply);
    return consume(c, st);
}

static uint32_t element_step(s7_word_length wl) {
    if (wl == S7_WL_BIT || wl == S7_WL_COUNTER || wl == S7_WL_TIMER) return 1;
    return (uint32_t)s7_word_length_size(wl);
}

static s7_status read_area_untimed(s7_client *c, s7_area area, uint16_t db, uint32_t start, s7_word_length wl,
                         uint32_t count, uint8_t *out, size_t out_size) {
    if (!c || (count && !out) || !s7_area_valid(area)) return S7_ERR_ARGUMENT;
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    if (wl == 0) wl = s7_area_word_length(area);
    size_t width = s7_word_length_size(wl);
    if (width == 0 || out_size != (size_t)count * width) return S7_ERR_ARGUMENT;
    uint32_t budget = c->pdu_length > 18 ? (uint32_t)c->pdu_length - 18 : 0;
    if (budget > 8191) budget = 8191;
    uint32_t max_chunk = (uint32_t)(budget / width);
    if (c->pdu_length < 24 || max_chunk < 1) return S7_ERR_PROTOCOL;
    if (wl == S7_WL_BIT) max_chunk = 1;
    S7_TRY(s7_check_address_range(start, wl, count));
    chunked_read read = {area, db, start, wl, count, max_chunk, element_step(wl), out};
    /* a read of nothing still asks the PLC once */
    read_jobs jobs = {build_area_read, handle_area_read, &read, count == 0 ? 1 : (count + max_chunk - 1) / max_chunk};
    return run_reads(c, &jobs);
}

s7_status s7_client_read_area(s7_client *c, s7_area area, uint16_t db, uint32_t start, s7_word_length wl,
                              uint32_t count, uint8_t *out, size_t out_size) {
    GUARD(c);
    if (!c) return S7_ERR_ARGUMENT;
    uint64_t t0 = s7_now_ms();
    s7_status st = read_area_untimed(c, area, db, start, wl, count, out, out_size);
    c->exec_time_ms = elapsed_ms(t0);
    return st;
}

static s7_status write_area_untimed(s7_client *c, s7_area area, uint16_t db, uint32_t start, s7_word_length wl,
                          const uint8_t *data, size_t size) {
    if (!c || (size && !data) || !s7_area_valid(area)) return S7_ERR_ARGUMENT;
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    if (wl == 0) wl = s7_area_word_length(area);
    size_t width = s7_word_length_size(wl);
    if (width == 0 || size % width) return S7_ERR_ARGUMENT;
    size_t budget = c->pdu_length > 35 ? (size_t)c->pdu_length - 35 : 0;
    if (budget > 8191) budget = 8191;
    size_t chunk = budget / width * width;
    if (chunk < width) return S7_ERR_PROTOCOL;
    if (wl == S7_WL_BIT) chunk = 1;
    S7_TRY(s7_check_address_range(start, wl, (size + width - 1) / width));
    if (size == 0) return write_chunk(c, area, db, start, wl, data, 0);
    for (size_t done = 0; done < size;) {
        size_t n = size - done < chunk ? size - done : chunk;
        S7_TRY(write_chunk(c, area, db, start + (uint32_t)(done / width) * element_step(wl), wl, data + done, n));
        done += n;
    }
    return S7_OK;
}

s7_status s7_client_write_area(s7_client *c, s7_area area, uint16_t db, uint32_t start, s7_word_length wl,
                               const uint8_t *data, size_t size) {
    GUARD(c);
    if (!c) return S7_ERR_ARGUMENT;
    uint64_t t0 = s7_now_ms();
    s7_status st = write_area_untimed(c, area, db, start, wl, data, size);
    c->exec_time_ms = elapsed_ms(t0);
    return st;
}

s7_status s7_client_db_read(s7_client *c, uint16_t db, uint32_t start, uint8_t *out, size_t size) {
    GUARD(c);
    if (size > UINT32_MAX) return S7_ERR_RANGE;
    return s7_client_read_area(c, S7_AREA_DB, db, start, S7_WL_BYTE, (uint32_t)size, out, size);
}
s7_status s7_client_db_write(s7_client *c, uint16_t db, uint32_t start, const uint8_t *data, size_t size) {
    GUARD(c);
    return s7_client_write_area(c, S7_AREA_DB, db, start, S7_WL_BYTE, data, size);
}
static s7_status area_read(s7_client *c, s7_area area, uint32_t start, uint8_t *out, size_t size) {
    if (size > UINT32_MAX) return S7_ERR_RANGE;
    return s7_client_read_area(c, area, 0, start, S7_WL_BYTE, (uint32_t)size, out, size);
}
s7_status s7_client_eb_read(s7_client *c, uint32_t start, uint8_t *out, size_t size) {
    GUARD(c);
    return area_read(c, S7_AREA_PE, start, out, size);
}
s7_status s7_client_eb_write(s7_client *c, uint32_t start, const uint8_t *data, size_t size) {
    GUARD(c);
    return s7_client_write_area(c, S7_AREA_PE, 0, start, S7_WL_BYTE, data, size);
}
s7_status s7_client_ab_read(s7_client *c, uint32_t start, uint8_t *out, size_t size) {
    GUARD(c);
    return area_read(c, S7_AREA_PA, start, out, size);
}
s7_status s7_client_ab_write(s7_client *c, uint32_t start, const uint8_t *data, size_t size) {
    GUARD(c);
    return s7_client_write_area(c, S7_AREA_PA, 0, start, S7_WL_BYTE, data, size);
}
s7_status s7_client_mb_read(s7_client *c, uint32_t start, uint8_t *out, size_t size) {
    GUARD(c);
    return area_read(c, S7_AREA_MK, start, out, size);
}
s7_status s7_client_mb_write(s7_client *c, uint32_t start, const uint8_t *data, size_t size) {
    GUARD(c);
    return s7_client_write_area(c, S7_AREA_MK, 0, start, S7_WL_BYTE, data, size);
}
s7_status s7_client_tm_read(s7_client *c, uint32_t start, uint32_t count, uint8_t *out) {
    GUARD(c);
    return s7_client_read_area(c, S7_AREA_TM, 0, start, S7_WL_TIMER, count, out, (size_t)count * 2);
}
s7_status s7_client_tm_write(s7_client *c, uint32_t start, uint32_t count, const uint8_t *data) {
    GUARD(c);
    return s7_client_write_area(c, S7_AREA_TM, 0, start, S7_WL_TIMER, data, (size_t)count * 2);
}
s7_status s7_client_ct_read(s7_client *c, uint32_t start, uint32_t count, uint8_t *out) {
    GUARD(c);
    return s7_client_read_area(c, S7_AREA_CT, 0, start, S7_WL_COUNTER, count, out, (size_t)count * 2);
}
s7_status s7_client_ct_write(s7_client *c, uint32_t start, uint32_t count, const uint8_t *data) {
    GUARD(c);
    return s7_client_write_area(c, S7_AREA_CT, 0, start, S7_WL_COUNTER, data, (size_t)count * 2);
}

static s7_status db_size(s7_client *c, uint16_t db, size_t *size) {
    s7_block_info info;
    S7_TRY(s7_client_get_block_info(c, S7_BLOCK_DB, db, &info));
    *size = info.mc7_size > 0 ? info.mc7_size : 65536;
    return S7_OK;
}

s7_status s7_client_db_get(s7_client *c, uint16_t db, size_t size, s7_bytes *out) {
    GUARD(c);
    if (!c || !out) return S7_ERR_ARGUMENT;
    out->data = NULL;
    out->size = 0;
    if (size == 0) S7_TRY(db_size(c, db, &size));
    uint8_t *data = malloc(size);
    if (!data) return S7_ERR_NO_MEMORY;
    s7_status st = s7_client_db_read(c, db, 0, data, size);
    if (st != S7_OK) {
        free(data);
        return st;
    }
    out->data = data;
    out->size = size;
    return S7_OK;
}

s7_status s7_client_db_fill(s7_client *c, uint16_t db, uint8_t filler, size_t size) {
    GUARD(c);
    if (!c) return S7_ERR_ARGUMENT;
    if (size == 0) S7_TRY(db_size(c, db, &size));
    uint8_t *data = malloc(size ? size : 1);
    if (!data) return S7_ERR_NO_MEMORY;
    memset(data, filler, size);
    s7_status st = s7_client_db_write(c, db, 0, data, size);
    free(data);
    return st;
}

static bool element_area(s7_area area) { return area == S7_AREA_CT || area == S7_AREA_TM; }

/* Copy the items of a block out of its bytes. */
static s7_status scatter(const s7_read_block *b, const uint8_t *data, size_t size, s7_multi_item *items) {
    for (size_t k = 0; k < b->item_count; k++) {
        s7_multi_item *it = &items[b->items[k]];
        if ((size_t)(it->start - b->start) + it->size > size) return S7_ERR_PROTOCOL;
        memcpy(it->data, data + (it->start - b->start), it->size);
    }
    return S7_OK;
}

/* Whether a packet is a single block that takes several requests, or that has nothing to read. */
static bool needs_own_read(const s7_read_packet *packet, uint32_t max_block) {
    return packet->block_count == 1 && (packet->blocks[0].length > max_block || packet->blocks[0].length == 0);
}

/* The packets of a read plan that take one request each. */
typedef struct packet_reads {
    const s7_read_packet **packets;
    s7_multi_item *items;
} packet_reads;

static s7_status build_packet_read(const s7_client *c, void *context, size_t i, uint16_t ref, s7_bytes *request) {
    (void)c;
    const s7_read_packet *packet = ((const packet_reads *)context)->packets[i];
    s7_range ranges[MAX_VARS];
    for (size_t k = 0; k < packet->block_count; k++) {
        const s7_read_block *b = &packet->blocks[k];
        ranges[k] = (s7_range){(s7_area)b->area, (uint16_t)b->db, b->start, b->length};
    }
    return s7_encode_multi_read(ref, ranges, packet->block_count, request);
}

static s7_status handle_packet_read(s7_client *c, void *context, size_t i, uint16_t ref, const s7_response *response) {
    const packet_reads *r = context;
    const s7_read_packet *packet = r->packets[i];
    const uint8_t *data[MAX_VARS];
    size_t sizes[MAX_VARS], failed;
    uint8_t code;
    s7_status st = s7_decode_multi_read(response, ref, packet->block_count, data, sizes, &failed, &code);
    if (st == S7_ERR_PLC) c->last_plc_error = code;
    for (size_t k = 0; st == S7_OK && k < packet->block_count; k++)
        st = scatter(&packet->blocks[k], data[k], sizes[k], r->items);
    return st;
}

static s7_status read_multi_untimed(s7_client *c, s7_multi_item *items, size_t count) {
    if (!c || (count && !items)) return S7_ERR_ARGUMENT;
    if (count == 0) return S7_OK;
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    size_t byte_items = 0;
    for (size_t i = 0; i < count; i++) {
        if (!s7_area_valid(items[i].area) || (items[i].size && !items[i].data)) return S7_ERR_ARGUMENT;
        if (!element_area(items[i].area)) byte_items++;
    }
    bool optimized = byte_items > 1;
    for (size_t i = 0; i < count; i++) {
        s7_word_length wl = optimized && !element_area(items[i].area) ? S7_WL_BYTE : s7_area_word_length(items[i].area);
        S7_TRY(s7_check_address_range(items[i].start, wl, items[i].size));
    }
    if (!optimized) {
        for (size_t i = 0; i < count; i++) {
            s7_multi_item *it = &items[i];
            size_t width = s7_area_element_size(it->area);
            S7_TRY(s7_client_read_area(c, it->area, it->db_number, it->start, 0, it->size, it->data,
                                       (size_t)it->size * width));
        }
        return S7_OK;
    }
    s7_read_item *reads = calloc(count, sizeof *reads);
    size_t *positions = calloc(count, sizeof *positions);
    if (!reads || !positions) {
        free(reads);
        free(positions);
        return S7_ERR_NO_MEMORY;
    }
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (element_area(items[i].area)) continue;
        reads[n] = (s7_read_item){items[i].area, items[i].area == S7_AREA_DB ? items[i].db_number : 0, items[i].start, 0,
                                  items[i].size};
        positions[n++] = i;
    }
    s7_read_plan plan;
    uint32_t max_block = c->pdu_length > 19 ? (uint32_t)c->pdu_length - 18 : 1;
    s7_status st = s7_plan_reads(reads, n, MULTI_READ_MAX_GAP, max_block, c->pdu_length, MAX_VARS, &plan);
    if (st == S7_OK) {
        /* The plan names items by their position in `reads`: map them back to the caller's array. */
        for (size_t p = 0; p < plan.packet_count; p++)
            for (size_t b = 0; b < plan.packets[p].block_count; b++) {
                s7_read_block *blk = &plan.packets[p].blocks[b];
                for (size_t k = 0; k < blk->item_count; k++) blk->items[k] = positions[blk->items[k]];
            }
        /* A block that does not fit one reply is a read of its own; the others go in plan order. */
        for (size_t p = 0; st == S7_OK && p < plan.packet_count; p++) {
            const s7_read_packet *packet = &plan.packets[p];
            if (!needs_own_read(packet, max_block)) continue;
            const s7_read_block *b = &packet->blocks[0];
            uint8_t *buffer = malloc(b->length ? b->length : 1);
            if (!buffer) {
                st = S7_ERR_NO_MEMORY;
                break;
            }
            st = s7_client_read_area(c, (s7_area)b->area, (uint16_t)b->db, b->start, S7_WL_BYTE, b->length, buffer,
                                     b->length);
            if (st == S7_OK) st = scatter(b, buffer, b->length, items);
            free(buffer);
        }
        packet_reads planned = {calloc(plan.packet_count ? plan.packet_count : 1, sizeof *planned.packets), items};
        if (st == S7_OK && !planned.packets) st = S7_ERR_NO_MEMORY;
        read_jobs jobs = {build_packet_read, handle_packet_read, &planned, 0};
        for (size_t p = 0; st == S7_OK && p < plan.packet_count; p++)
            if (!needs_own_read(&plan.packets[p], max_block)) planned.packets[jobs.count++] = &plan.packets[p];
        if (st == S7_OK) st = run_reads(c, &jobs);
        free(planned.packets);
        s7_read_plan_free(&plan);
    }
    free(reads);
    free(positions);
    if (st != S7_OK) return st;
    for (size_t i = 0; i < count; i++) {
        s7_multi_item *it = &items[i];
        if (!element_area(it->area)) continue;
        S7_TRY(s7_client_read_area(c, it->area, 0, it->start, 0, it->size, it->data, (size_t)it->size * 2));
    }
    return S7_OK;
}

s7_status s7_client_read_multi(s7_client *c, s7_multi_item *items, size_t count) {
    GUARD(c);
    if (!c) return S7_ERR_ARGUMENT;
    uint64_t t0 = s7_now_ms();
    s7_status st = read_multi_untimed(c, items, count);
    c->exec_time_ms = elapsed_ms(t0);
    return st;
}

static s7_status write_multi_untimed(s7_client *c, const s7_multi_item *items, size_t count) {
    if (!c || (count && !items)) return S7_ERR_ARGUMENT;
    if (count > MAX_VARS) return S7_ERR_ARGUMENT;
    for (size_t i = 0; i < count; i++) {
        if (!s7_area_valid(items[i].area) || (items[i].size && !items[i].data)) return S7_ERR_ARGUMENT;
        S7_TRY(s7_check_address_range(items[i].start, s7_area_word_length(items[i].area), items[i].size));
    }
    for (size_t i = 0; i < count; i++) {
        const s7_multi_item *it = &items[i];
        S7_TRY(s7_client_write_area(c, it->area, it->db_number, it->start, 0, it->data,
                                    (size_t)it->size * s7_area_element_size(it->area)));
    }
    return S7_OK;
}

s7_status s7_client_write_multi(s7_client *c, const s7_multi_item *items, size_t count) {
    GUARD(c);
    if (!c) return S7_ERR_ARGUMENT;
    uint64_t t0 = s7_now_ms();
    s7_status st = write_multi_untimed(c, items, count);
    c->exec_time_ms = elapsed_ms(t0);
    return st;
}

/* ---- tags ---- */

s7_status s7_client_read_tag(s7_client *c, const s7_tag *tag, s7_value **values, size_t *count) {
    GUARD(c);
    if (!c || !tag || !values || !count) return S7_ERR_ARGUMENT;
    if (tag->db > UINT16_MAX) return S7_ERR_RANGE;
    size_t size;
    S7_TRY(s7_tag_size(tag, &size));
    if (size > UINT32_MAX) return S7_ERR_RANGE;
    uint8_t *data = malloc(size ? size : 1);
    if (!data) return S7_ERR_NO_MEMORY;
    s7_status st = s7_client_read_area(c, tag->area, (uint16_t)tag->db, tag->offset, S7_WL_BYTE, (uint32_t)size, data,
                                       size);
    if (st == S7_OK) st = s7_decode_tag(tag, data, size, values, count);
    free(data);
    return st;
}

s7_status s7_client_write_tag(s7_client *c, const s7_tag *tag, const s7_value *values, size_t count) {
    GUARD(c);
    if (!c || !tag || (count && !values)) return S7_ERR_ARGUMENT;
    if (tag->db > UINT16_MAX) return S7_ERR_RANGE;
    size_t size;
    S7_TRY(s7_tag_size(tag, &size));
    if (size > UINT32_MAX) return S7_ERR_RANGE;
    uint8_t *current = calloc(size ? size : 1, 1);
    if (!current) return S7_ERR_NO_MEMORY;
    s7_status st = S7_OK;
    /* A BOOL keeps the other bits of its byte: read them first. */
    if (strcmp(tag->datatype, "BOOL") == 0)
        st = s7_client_read_area(c, tag->area, (uint16_t)tag->db, tag->offset, S7_WL_BYTE, (uint32_t)size, current, size);
    s7_bytes encoded = {NULL, 0};
    if (st == S7_OK) st = s7_encode_tag(tag, current, size, values, count, &encoded);
    if (st == S7_OK) st = s7_client_write_area(c, tag->area, (uint16_t)tag->db, tag->offset, S7_WL_BYTE, encoded.data,
                                               encoded.size);
    s7_bytes_free(&encoded);
    free(current);
    return st;
}

/* ---- USER_DATA ---- */

/* Exchange USER_DATA requests until the last fragment; out gets the joined payloads. With `szl`, the first payload
   starts with the SZL ID and index, which are dropped. */
static s7_status user_data(s7_client *c, s7_bytes *first, uint16_t first_ref, uint8_t group, uint8_t sub, bool szl,
                           bool null_ack_ok, s7_bytes *out) {
    s7_buf joined;
    s7_buf_init(&joined);
    s7_bytes request = *first;
    uint16_t ref = first_ref;
    s7_status st = S7_OK;
    bool have_du = false;
    uint8_t du = 0;
    for (unsigned fragment = 0;; fragment++) {
        if (fragment >= FRAGMENT_LIMIT) {
            st = S7_ERR_PROTOCOL;
            break;
        }
        s7_bytes reply;
        st = exchange(c, &request, &reply);
        s7_bytes_free(&request);
        if (st != S7_OK) break;
        s7_userdata_response r;
        st = s7_decode_userdata_response(reply.data, reply.size, ref, group, sub, &r);
        if (st == S7_ERR_PLC) {
            c->last_plc_error = r.error ? r.error : r.return_code;
            s7_bytes_free(&reply);
            break;
        }
        if (st != S7_OK) {
            s7_bytes_free(&reply);
            st = consume(c, st);
            break;
        }
        if (fragment > 0 && have_du && r.data_unit_reference != du) {
            s7_bytes_free(&reply);
            st = io_failed(c, S7_ERR_PROTOCOL);
            break;
        }
        have_du = true;
        du = r.data_unit_reference;
        const uint8_t *p = r.payload;
        size_t n = r.payload_size;
        if (szl && fragment == 0) {
            if (n < 4) {
                n = 0;
            } else {
                p += 4;
                n -= 4;
            }
        }
        if (fragment == 0 && n == 0 && r.payload_size == 0 && !null_ack_ok && !szl) {
            /* an empty answer is still an answer */
        }
        s7_buf_append(&joined, p, n);
        bool more = r.more;
        uint8_t sequence = r.sequence;
        s7_bytes_free(&reply);
        if (!more) break;
        ref = next_reference(c);
        st = s7_encode_userdata_next(ref, group, sub, sequence, &request);
        if (st != S7_OK) break;
    }
    if (st != S7_OK) {
        s7_buf_free(&joined);
        return st;
    }
    return s7_buf_take(&joined, out);
}

s7_status s7_client_read_szl(s7_client *c, uint16_t id, uint16_t index, s7_bytes *payload) {
    GUARD(c);
    if (!c || !payload) return S7_ERR_ARGUMENT;
    uint16_t ref = next_reference(c);
    s7_bytes request;
    S7_TRY(s7_encode_read_szl(ref, id, index, &request));
    return user_data(c, &request, ref, S7_GROUP_SZL, S7_SUB_READ_SZL, true, false, payload);
}

s7_status s7_client_read_szl_list(s7_client *c, uint16_t **ids, size_t *count) {
    GUARD(c);
    if (!c || !ids || !count) return S7_ERR_ARGUMENT;
    s7_bytes p;
    S7_TRY(s7_client_read_szl(c, 0x0000, 0, &p));
    *ids = NULL;
    *count = 0;
    /* LENTHDR (2) N_DR (2), then 2-byte IDs. */
    size_t n = p.size >= 4 ? (p.size - 4) / 2 : 0;
    if (n) {
        *ids = malloc(n * sizeof **ids);
        if (!*ids) {
            s7_bytes_free(&p);
            return S7_ERR_NO_MEMORY;
        }
        for (size_t i = 0; i < n; i++) (*ids)[i] = (uint16_t)(p.data[4 + 2 * i] << 8 | p.data[5 + 2 * i]);
    }
    *count = n;
    s7_bytes_free(&p);
    return S7_OK;
}

s7_status s7_client_get_cpu_info(s7_client *c, s7_cpu_info *info) {
    GUARD(c);
    if (!info) return S7_ERR_ARGUMENT;
    s7_bytes p;
    S7_TRY(s7_client_read_szl(c, 0x001C, 0, &p));
    s7_parse_cpu_info(p.data, p.size, info);
    s7_bytes_free(&p);
    return S7_OK;
}

s7_status s7_client_get_cpu_state(s7_client *c, s7_cpu_status *state) {
    GUARD(c);
    if (!state) return S7_ERR_ARGUMENT;
    s7_bytes p;
    S7_TRY(s7_client_read_szl(c, 0x0424, 0, &p));
    s7_status st = s7_parse_cpu_state(p.data, p.size, state);
    s7_bytes_free(&p);
    return st == S7_OK ? S7_OK : S7_ERR_PROTOCOL;
}

s7_status s7_client_get_cp_info(s7_client *c, s7_cp_info *info) {
    GUARD(c);
    if (!info) return S7_ERR_ARGUMENT;
    s7_bytes p;
    S7_TRY(s7_client_read_szl(c, 0x0131, 1, &p));
    s7_parse_cp_info(p.data, p.size, info);
    s7_bytes_free(&p);
    return S7_OK;
}

s7_status s7_client_get_order_code(s7_client *c, s7_order_code *code) {
    GUARD(c);
    if (!code) return S7_ERR_ARGUMENT;
    s7_bytes p;
    S7_TRY(s7_client_read_szl(c, 0x0011, 0, &p));
    s7_parse_order_code(p.data, p.size, code);
    s7_bytes_free(&p);
    return S7_OK;
}

s7_status s7_client_get_protection(s7_client *c, s7_protection *protection) {
    GUARD(c);
    if (!protection) return S7_ERR_ARGUMENT;
    s7_bytes p;
    S7_TRY(s7_client_read_szl(c, 0x0232, 4, &p));
    s7_parse_protection(p.data, p.size, protection);
    s7_bytes_free(&p);
    return S7_OK;
}

s7_status s7_client_read_diagnostic_buffer(s7_client *c, s7_diag_entry **entries, size_t *count) {
    GUARD(c);
    if (!entries || !count) return S7_ERR_ARGUMENT;
    *entries = NULL;
    *count = 0;
    s7_bytes p;
    S7_TRY(s7_client_read_szl(c, 0x00A0, 0, &p));
    s7_status st = S7_ERR_PROTOCOL;
    if (p.size >= 4) {
        uint16_t length = (uint16_t)(p.data[0] << 8 | p.data[1]), records = (uint16_t)(p.data[2] << 8 | p.data[3]);
        /* python-snap7 reads the announced records and ignores bytes after them. */
        size_t end = 4 + (size_t)records * 20;
        if (length == 20 && p.size >= end) {
            s7_szl szl = {0x00A0, 0, length, records, p.data + 4, end - 4};
            *entries = malloc((records ? records : 1) * sizeof **entries);
            st = *entries ? s7_parse_diagnostic_buffer(&szl, *entries, count) : S7_ERR_NO_MEMORY;
            if (st != S7_OK) {
                free(*entries);
                *entries = NULL;
                *count = 0;
                if (st != S7_ERR_NO_MEMORY) st = S7_ERR_PROTOCOL;
            }
        }
    }
    s7_bytes_free(&p);
    return st;
}

s7_status s7_client_get_plc_datetime(s7_client *c, s7_datetime *value) {
    GUARD(c);
    if (!c || !value) return S7_ERR_ARGUMENT;
    uint16_t ref = next_reference(c);
    s7_bytes request, payload;
    S7_TRY(s7_encode_read_clock(ref, &request));
    S7_TRY(user_data(c, &request, ref, S7_GROUP_CLOCK, S7_SUB_READ_CLOCK, false, false, &payload));
    s7_status st = s7_decode_plc_datetime(payload.data, payload.size, value);
    s7_bytes_free(&payload);
    return st == S7_OK ? S7_OK : S7_ERR_PROTOCOL;
}

s7_status s7_client_set_plc_datetime(s7_client *c, const s7_datetime *value) {
    GUARD(c);
    if (!c || !value) return S7_ERR_ARGUMENT;
    uint8_t clock[10];
    S7_TRY(s7_encode_plc_datetime(value, clock));
    uint16_t ref = next_reference(c);
    s7_bytes request, payload;
    S7_TRY(s7_encode_set_clock(ref, clock, &request));
    S7_TRY(user_data(c, &request, ref, S7_GROUP_CLOCK, S7_SUB_SET_CLOCK, false, true, &payload));
    s7_bytes_free(&payload);
    return S7_OK;
}

s7_status s7_client_set_plc_system_datetime(s7_client *c) {
    GUARD(c);
    time_t now = time(NULL);
    struct tm local;
#ifdef _WIN32
    if (localtime_s(&local, &now) != 0) return S7_ERR_IO;
#else
    if (!localtime_r(&now, &local)) return S7_ERR_IO;
#endif
    s7_datetime value = {local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min,
                         local.tm_sec > 59 ? 59 : local.tm_sec, 0, local.tm_wday + 1};
    return s7_client_set_plc_datetime(c, &value);
}

s7_status s7_client_set_session_password(s7_client *c, const char *password) {
    GUARD(c);
    if (!c || !password) return S7_ERR_ARGUMENT;
    uint8_t encoded[8];
    S7_TRY(s7_encode_password(password, encoded));
    uint16_t ref = next_reference(c);
    s7_bytes request, payload;
    S7_TRY(s7_encode_set_password(ref, encoded, &request));
    S7_TRY(user_data(c, &request, ref, S7_GROUP_SECURITY, S7_SUB_SET_PASSWORD, false, true, &payload));
    s7_bytes_free(&payload);
    return S7_OK;
}

s7_status s7_client_clear_session_password(s7_client *c) {
    GUARD(c);
    if (!c) return S7_ERR_ARGUMENT;
    uint16_t ref = next_reference(c);
    s7_bytes request, payload;
    S7_TRY(s7_encode_clear_password(ref, &request));
    S7_TRY(user_data(c, &request, ref, S7_GROUP_SECURITY, S7_SUB_CLEAR_PASSWORD, false, true, &payload));
    s7_bytes_free(&payload);
    return S7_OK;
}

/* ---- blocks ---- */

s7_status s7_client_list_blocks(s7_client *c, s7_block_counts *counts) {
    GUARD(c);
    if (!c || !counts) return S7_ERR_ARGUMENT;
    uint16_t ref = next_reference(c);
    s7_bytes request, payload;
    S7_TRY(s7_encode_list_blocks(ref, &request));
    S7_TRY(user_data(c, &request, ref, S7_GROUP_BLOCKS, S7_SUB_LIST_BLOCKS, false, false, &payload));
    s7_status st = s7_decode_block_counts(payload.data, payload.size, counts);
    s7_bytes_free(&payload);
    return st == S7_OK ? S7_OK : S7_ERR_PROTOCOL;
}

s7_status s7_client_list_blocks_of_type(s7_client *c, s7_block_type type, s7_block_entry **entries, size_t *count) {
    GUARD(c);
    if (!c || !entries || !count || !s7_block_type_valid(type)) return S7_ERR_ARGUMENT;
    *entries = NULL;
    *count = 0;
    uint16_t ref = next_reference(c);
    s7_bytes request, payload;
    S7_TRY(s7_encode_list_blocks_of_type(ref, type, &request));
    S7_TRY(user_data(c, &request, ref, S7_GROUP_BLOCKS, S7_SUB_LIST_BLOCKS_OF_TYPE, false, false, &payload));
    size_t n = 0;
    s7_status st = s7_block_entry_count(payload.size, &n);
    if (st == S7_OK && n) {
        *entries = malloc(n * sizeof **entries);
        st = *entries ? s7_decode_block_entries(payload.data, payload.size, *entries) : S7_ERR_NO_MEMORY;
    }
    s7_bytes_free(&payload);
    if (st != S7_OK) {
        free(*entries);
        *entries = NULL;
        return st == S7_ERR_NO_MEMORY ? st : S7_ERR_PROTOCOL;
    }
    *count = n;
    return S7_OK;
}

s7_status s7_client_get_block_info(s7_client *c, s7_block_type type, uint16_t number, s7_block_info *info) {
    GUARD(c);
    if (!c || !info || !s7_block_type_valid(type)) return S7_ERR_ARGUMENT;
    uint16_t ref = next_reference(c);
    s7_bytes request, payload;
    S7_TRY(s7_encode_block_info(ref, type, number, &request));
    S7_TRY(user_data(c, &request, ref, S7_GROUP_BLOCKS, S7_SUB_BLOCK_INFO, false, false, &payload));
    s7_status st = s7_decode_block_info(payload.data, payload.size, info);
    s7_bytes_free(&payload);
    return st == S7_OK ? S7_OK : S7_ERR_PROTOCOL;
}

/* Run a request whose ACK_DATA the decoder `check` accepts. */
typedef s7_status (*check_fn)(const s7_response *response, uint16_t reference);

static s7_status simple_job(s7_client *c, const s7_bytes *request, uint16_t ref, check_fn check) {
    s7_bytes reply;
    s7_response response;
    S7_TRY(exchange_response(c, request, &reply, &response));
    s7_status st = check(&response, ref);
    s7_bytes_free(&reply);
    return consume(c, st);
}

static s7_status upload_blocks(s7_client *c, s7_block_type type, uint16_t number, bool header, s7_bytes *out) {
    if (!c || !out || !s7_block_type_valid(type)) return S7_ERR_ARGUMENT;
    out->data = NULL;
    out->size = 0;
    uint16_t ref = next_reference(c);
    s7_bytes request, reply;
    S7_TRY(s7_encode_start_upload(ref, type, number, &request));
    s7_response response;
    s7_status st = exchange_response(c, &request, &reply, &response);
    s7_bytes_free(&request);
    if (st != S7_OK) return st;
    uint8_t id;
    bool has_size;
    uint32_t load_size;
    st = consume(c, s7_decode_start_upload(&response, ref, &id, &has_size, &load_size));
    s7_bytes_free(&reply);
    if (st != S7_OK) return st;
    s7_buf block;
    s7_buf_init(&block);
    bool last = false;
    for (unsigned fragment = 0; st == S7_OK && !last; fragment++) {
        if (fragment >= FRAGMENT_LIMIT) {
            st = S7_ERR_PROTOCOL;
            break;
        }
        ref = next_reference(c);
        st = s7_encode_upload(ref, id, &request);
        if (st != S7_OK) break;
        st = exchange_response(c, &request, &reply, &response);
        s7_bytes_free(&request);
        if (st != S7_OK) break;
        const uint8_t *data;
        size_t size;
        st = consume(c, s7_decode_upload(&response, ref, &last, &data, &size));
        if (st == S7_OK) s7_buf_append(&block, data, size);
        s7_bytes_free(&reply);
    }
    if (st == S7_OK) {
        ref = next_reference(c);
        st = s7_encode_end_upload(ref, id, &request);
        if (st == S7_OK) {
            st = simple_job(c, &request, ref, s7_decode_end_upload);
            s7_bytes_free(&request);
        }
    }
    if (st == S7_OK && !header) {
        /* The MC7 code: the size the compact header declares, right after it (a footer follows it). */
        size_t mc7 = block.size >= 36 ? (size_t)(block.data[34] << 8 | block.data[35]) : 0;
        if (block.size < 36 || 36 + mc7 > block.size)
            st = S7_ERR_PROTOCOL;
        else {
            memmove(block.data, block.data + 36, mc7);
            block.size = mc7;
        }
    }
    if (st != S7_OK) {
        s7_buf_free(&block);
        return st;
    }
    return s7_buf_take(&block, out);
}

s7_status s7_client_full_upload(s7_client *c, s7_block_type type, uint16_t number, s7_bytes *block) {
    GUARD(c);
    return upload_blocks(c, type, number, true, block);
}

s7_status s7_client_upload(s7_client *c, s7_block_type type, uint16_t number, s7_bytes *code) {
    GUARD(c);
    return upload_blocks(c, type, number, false, code);
}

/* Receive a JOB the PLC sends during a download. */
static s7_status receive_job(s7_client *c, s7_bytes *pdu, s7_job *job) {
    S7_TRY(io_failed(c, receive_pdu(c, pdu)));
    if (s7_decode_job(pdu->data, pdu->size, job) != S7_OK) {
        s7_bytes_free(pdu);
        return io_failed(c, S7_ERR_PROTOCOL);
    }
    return S7_OK;
}

s7_status s7_client_download(s7_client *c, s7_block_type type, uint16_t number, const uint8_t *block, size_t size) {
    GUARD(c);
    if (!c || (size && !block) || !s7_block_type_valid(type)) return S7_ERR_ARGUMENT;
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    uint32_t mc7;
    if (size >= 36 && block[2] == 1 && block[4] == 5)
        mc7 = (uint32_t)(block[34] << 8 | block[35]);
    else
        mc7 = (uint32_t)(size >= 36 ? size - 36 : size);
    if (size > 999999) return S7_ERR_RANGE;
    uint16_t ref = next_reference(c);
    s7_bytes request;
    S7_TRY(s7_encode_request_download(ref, type, number, (uint32_t)size, mc7, &request));
    s7_status st = simple_job(c, &request, ref, s7_decode_request_download);
    s7_bytes_free(&request);
    if (st != S7_OK) return st;
    size_t max_slice = c->pdu_length > 18 ? (size_t)c->pdu_length - 18 : 0;
    if (max_slice == 0) return io_failed(c, S7_ERR_PROTOCOL);
    size_t offset = 0;
    for (unsigned fragment = 0;; fragment++) {
        if (fragment >= FRAGMENT_LIMIT) return io_failed(c, S7_ERR_PROTOCOL);
        s7_bytes pdu;
        s7_job job;
        S7_TRY(receive_job(c, &pdu, &job));
        st = s7_validate_download_service(&job, S7_FUNC_DOWNLOAD, type, number);
        uint16_t sequence = job.reference;
        s7_bytes_free(&pdu);
        if (st != S7_OK) return io_failed(c, S7_ERR_PROTOCOL);
        size_t n = size - offset < max_slice ? size - offset : max_slice;
        bool last = offset + n == size;
        s7_bytes answer;
        S7_TRY(io_failed(c, s7_encode_download_fragment(sequence, last, block + offset, n, &answer)));
        offset += n;
        st = io_failed(c, send_pdu(c, answer.data, answer.size));
        s7_bytes_free(&answer);
        if (st != S7_OK) return st;
        if (last) break;
    }
    s7_bytes pdu;
    s7_job job;
    S7_TRY(receive_job(c, &pdu, &job));
    st = s7_validate_download_service(&job, S7_FUNC_DOWNLOAD_ENDED, type, number);
    uint16_t sequence = job.reference;
    s7_bytes_free(&pdu);
    if (st != S7_OK) return io_failed(c, S7_ERR_PROTOCOL);
    s7_bytes answer;
    S7_TRY(io_failed(c, s7_encode_download_ended(sequence, &answer)));
    st = io_failed(c, send_pdu(c, answer.data, answer.size));
    s7_bytes_free(&answer);
    return st;
}

static s7_status control(s7_client *c, s7_status (*encode)(uint16_t, s7_bytes *), uint8_t function) {
    if (!c) return S7_ERR_ARGUMENT;
    uint16_t ref = next_reference(c);
    s7_bytes request, reply;
    S7_TRY(encode(ref, &request));
    s7_response response;
    s7_status st = exchange_response(c, &request, &reply, &response);
    s7_bytes_free(&request);
    if (st != S7_OK) return st;
    st = s7_decode_plc_control(&response, ref, function);
    s7_bytes_free(&reply);
    return consume(c, st);
}

s7_status s7_client_plc_stop(s7_client *c) { return control(c, s7_encode_plc_stop, S7_FUNC_PLC_STOP); }
s7_status s7_client_plc_hot_start(s7_client *c) { return control(c, s7_encode_plc_hot_start, S7_FUNC_PLC_CONTROL); }
s7_status s7_client_plc_cold_start(s7_client *c) { return control(c, s7_encode_plc_cold_start, S7_FUNC_PLC_CONTROL); }
s7_status s7_client_compress(s7_client *c) { return control(c, s7_encode_compress, S7_FUNC_PLC_CONTROL); }
s7_status s7_client_copy_ram_to_rom(s7_client *c) { return control(c, s7_encode_copy_ram_to_rom, S7_FUNC_PLC_CONTROL); }

s7_status s7_client_delete(s7_client *c, s7_block_type type, uint16_t number) {
    GUARD(c);
    if (!c || !s7_block_type_valid(type)) return S7_ERR_ARGUMENT;
    uint16_t ref = next_reference(c);
    s7_bytes request, reply;
    S7_TRY(s7_encode_delete_block(ref, type, number, &request));
    s7_response response;
    s7_status st = exchange_response(c, &request, &reply, &response);
    s7_bytes_free(&request);
    if (st != S7_OK) return st;
    st = s7_decode_plc_control(&response, ref, S7_FUNC_PLC_CONTROL);
    s7_bytes_free(&reply);
    return consume(c, st);
}

int s7_client_exec_time(const s7_client *c) { return c ? c->exec_time_ms : 0; }

/* ---- asynchronous jobs (Snap7's Cli_As* functions): the synchronous function on a background thread ---- */

static s7_status run_read_area(s7_client *c, const job_args *a) {
    return s7_client_read_area(c, a->area, a->db, a->start, a->wl, a->count, a->out, a->size);
}
static s7_status run_write_area(s7_client *c, const job_args *a) {
    return s7_client_write_area(c, a->area, a->db, a->start, a->wl, a->in, a->size);
}
static s7_status run_db_get(s7_client *c, const job_args *a) { return s7_client_db_get(c, a->db, a->size, a->bytes); }
static s7_status run_db_fill(s7_client *c, const job_args *a) {
    return s7_client_db_fill(c, a->db, a->filler, a->size);
}
static s7_status run_read_szl(s7_client *c, const job_args *a) {
    return s7_client_read_szl(c, a->id, a->index, a->bytes);
}
static s7_status run_read_szl_list(s7_client *c, const job_args *a) {
    return s7_client_read_szl_list(c, a->ids, a->found);
}
static s7_status run_list_blocks_of_type(s7_client *c, const job_args *a) {
    return s7_client_list_blocks_of_type(c, a->type, a->entries, a->found);
}
static s7_status run_full_upload(s7_client *c, const job_args *a) {
    return s7_client_full_upload(c, a->type, a->db, a->bytes);
}
static s7_status run_upload(s7_client *c, const job_args *a) { return s7_client_upload(c, a->type, a->db, a->bytes); }
static s7_status run_download(s7_client *c, const job_args *a) {
    return s7_client_download(c, a->type, a->db, a->in, a->size);
}
static s7_status run_copy_ram_to_rom(s7_client *c, const job_args *a) {
    (void)a;
    return s7_client_copy_ram_to_rom(c);
}
static s7_status run_compress(s7_client *c, const job_args *a) {
    (void)a;
    return s7_client_compress(c);
}

static void job_worker(void *argument) {
    s7_client *c = argument;
    job_owner = c;
    s7_mutex_lock(&c->lock); /* s7_client_as_start holds the lock until the job is fully recorded */
    job_fn run = c->job.run;
    job_args args = c->job.args;
    s7_client_op op = c->job.op;
    s7_mutex_unlock(&c->lock);
    uint64_t t0 = s7_now_ms();
    s7_status st = run(c, &args);
    int took = elapsed_ms(t0);
    s7_mutex_lock(&c->lock);
    c->exec_time_ms = took;
    c->job.result = st;
    c->job.done = true;
    s7_client_completion callback = c->on_done;
    void *context = c->done_context;
    s7_mutex_unlock(&c->lock);
    if (callback) callback(context, op, st);
    job_owner = NULL;
}

/* Take the finished job's thread (under the lock) so exactly one caller joins it. */
static s7_thread take_finished(s7_client *c) {
    c->job.started = false;
    return c->job.thread;
}

static s7_status start_job(s7_client *c, s7_client_op op, job_fn run, const job_args *args) {
    if (!c) return S7_ERR_ARGUMENT;
    if (job_owner == c) return S7_ERR_BUSY; /* from the completion callback: the job is not collected yet */
    s7_mutex_lock(&c->lock);
    if (c->job.started && !c->job.done) {
        s7_mutex_unlock(&c->lock);
        return S7_ERR_BUSY;
    }
    bool uncollected = c->job.started;
    s7_thread finished;
    if (uncollected) finished = take_finished(c);
    s7_mutex_unlock(&c->lock);
    if (uncollected) s7_thread_join(finished); /* a finished job nobody asked about: a new one replaces it */
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    s7_mutex_lock(&c->lock);
    c->job.op = op;
    c->job.run = run;
    c->job.args = *args;
    c->job.done = false;
    c->job.result = S7_ERR_BUSY;
    bool ok = s7_thread_start(&c->job.thread, job_worker, c);
    c->job.started = ok;
    s7_mutex_unlock(&c->lock);
    return ok ? S7_OK : S7_ERR_NO_MEMORY;
}

void s7_client_set_as_callback(s7_client *c, s7_client_completion callback, void *context) {
    if (!c) return;
    s7_mutex_lock(&c->lock);
    c->on_done = callback;
    c->done_context = context;
    s7_mutex_unlock(&c->lock);
}

s7_status s7_client_check_as_completion(s7_client *c) {
    if (!c || job_owner == c) return S7_ERR_ARGUMENT;
    s7_mutex_lock(&c->lock);
    s7_status st = !c->job.started ? S7_ERR_ARGUMENT : !c->job.done ? S7_ERR_BUSY : c->job.result;
    bool finished = c->job.started && c->job.done;
    s7_thread thread;
    if (finished) thread = take_finished(c);
    s7_mutex_unlock(&c->lock);
    if (finished) s7_thread_join(thread);
    return st;
}

s7_status s7_client_wait_as_completion(s7_client *c, int timeout_ms) {
    uint64_t deadline = s7_now_ms() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms);
    for (;;) {
        s7_status st = s7_client_check_as_completion(c);
        if (st != S7_ERR_BUSY) return st;
        if (timeout_ms >= 0 && s7_now_ms() >= deadline) return S7_ERR_TIMEOUT;
        s7_sleep_ms(1);
    }
}

s7_status s7_client_as_read_area(s7_client *c, s7_area area, uint16_t db, uint32_t start, s7_word_length wl,
                                 uint32_t count, uint8_t *out, size_t out_size) {
    if (count && !out) return S7_ERR_ARGUMENT;
    job_args a = {.area = area, .db = db, .start = start, .wl = wl, .count = count, .out = out, .size = out_size};
    return start_job(c, S7_OP_READ_AREA, run_read_area, &a);
}
s7_status s7_client_as_write_area(s7_client *c, s7_area area, uint16_t db, uint32_t start, s7_word_length wl,
                                  const uint8_t *data, size_t size) {
    if (size && !data) return S7_ERR_ARGUMENT;
    job_args a = {.area = area, .db = db, .start = start, .wl = wl, .in = data, .size = size};
    return start_job(c, S7_OP_WRITE_AREA, run_write_area, &a);
}
static s7_status as_bytes_read(s7_client *c, s7_area area, uint16_t db, uint32_t start, uint8_t *out, size_t size) {
    if (size > UINT32_MAX) return S7_ERR_RANGE;
    return s7_client_as_read_area(c, area, db, start, S7_WL_BYTE, (uint32_t)size, out, size);
}
s7_status s7_client_as_db_read(s7_client *c, uint16_t db, uint32_t start, uint8_t *out, size_t size) {
    return as_bytes_read(c, S7_AREA_DB, db, start, out, size);
}
s7_status s7_client_as_db_write(s7_client *c, uint16_t db, uint32_t start, const uint8_t *data, size_t size) {
    return s7_client_as_write_area(c, S7_AREA_DB, db, start, S7_WL_BYTE, data, size);
}
s7_status s7_client_as_eb_read(s7_client *c, uint32_t start, uint8_t *out, size_t size) {
    return as_bytes_read(c, S7_AREA_PE, 0, start, out, size);
}
s7_status s7_client_as_eb_write(s7_client *c, uint32_t start, const uint8_t *data, size_t size) {
    return s7_client_as_write_area(c, S7_AREA_PE, 0, start, S7_WL_BYTE, data, size);
}
s7_status s7_client_as_ab_read(s7_client *c, uint32_t start, uint8_t *out, size_t size) {
    return as_bytes_read(c, S7_AREA_PA, 0, start, out, size);
}
s7_status s7_client_as_ab_write(s7_client *c, uint32_t start, const uint8_t *data, size_t size) {
    return s7_client_as_write_area(c, S7_AREA_PA, 0, start, S7_WL_BYTE, data, size);
}
s7_status s7_client_as_mb_read(s7_client *c, uint32_t start, uint8_t *out, size_t size) {
    return as_bytes_read(c, S7_AREA_MK, 0, start, out, size);
}
s7_status s7_client_as_mb_write(s7_client *c, uint32_t start, const uint8_t *data, size_t size) {
    return s7_client_as_write_area(c, S7_AREA_MK, 0, start, S7_WL_BYTE, data, size);
}
s7_status s7_client_as_tm_read(s7_client *c, uint32_t start, uint32_t count, uint8_t *out) {
    return s7_client_as_read_area(c, S7_AREA_TM, 0, start, S7_WL_TIMER, count, out, (size_t)count * 2);
}
s7_status s7_client_as_tm_write(s7_client *c, uint32_t start, uint32_t count, const uint8_t *data) {
    return s7_client_as_write_area(c, S7_AREA_TM, 0, start, S7_WL_TIMER, data, (size_t)count * 2);
}
s7_status s7_client_as_ct_read(s7_client *c, uint32_t start, uint32_t count, uint8_t *out) {
    return s7_client_as_read_area(c, S7_AREA_CT, 0, start, S7_WL_COUNTER, count, out, (size_t)count * 2);
}
s7_status s7_client_as_ct_write(s7_client *c, uint32_t start, uint32_t count, const uint8_t *data) {
    return s7_client_as_write_area(c, S7_AREA_CT, 0, start, S7_WL_COUNTER, data, (size_t)count * 2);
}
s7_status s7_client_as_db_get(s7_client *c, uint16_t db, size_t size, s7_bytes *out) {
    if (!out) return S7_ERR_ARGUMENT;
    job_args a = {.db = db, .size = size, .bytes = out};
    return start_job(c, S7_OP_DB_GET, run_db_get, &a);
}
s7_status s7_client_as_db_fill(s7_client *c, uint16_t db, uint8_t filler, size_t size) {
    job_args a = {.db = db, .filler = filler, .size = size};
    return start_job(c, S7_OP_DB_FILL, run_db_fill, &a);
}
s7_status s7_client_as_read_szl(s7_client *c, uint16_t id, uint16_t index, s7_bytes *payload) {
    if (!payload) return S7_ERR_ARGUMENT;
    job_args a = {.id = id, .index = index, .bytes = payload};
    return start_job(c, S7_OP_READ_SZL, run_read_szl, &a);
}
s7_status s7_client_as_read_szl_list(s7_client *c, uint16_t **ids, size_t *count) {
    if (!ids || !count) return S7_ERR_ARGUMENT;
    job_args a = {.ids = ids, .found = count};
    return start_job(c, S7_OP_READ_SZL_LIST, run_read_szl_list, &a);
}
s7_status s7_client_as_list_blocks_of_type(s7_client *c, s7_block_type type, s7_block_entry **entries,
                                           size_t *count) {
    if (!entries || !count) return S7_ERR_ARGUMENT;
    job_args a = {.type = type, .entries = entries, .found = count};
    return start_job(c, S7_OP_LIST_BLOCKS_OF_TYPE, run_list_blocks_of_type, &a);
}
s7_status s7_client_as_full_upload(s7_client *c, s7_block_type type, uint16_t number, s7_bytes *block) {
    if (!block) return S7_ERR_ARGUMENT;
    job_args a = {.type = type, .db = number, .bytes = block};
    return start_job(c, S7_OP_UPLOAD, run_full_upload, &a);
}
s7_status s7_client_as_upload(s7_client *c, s7_block_type type, uint16_t number, s7_bytes *code) {
    if (!code) return S7_ERR_ARGUMENT;
    job_args a = {.type = type, .db = number, .bytes = code};
    return start_job(c, S7_OP_UPLOAD, run_upload, &a);
}
s7_status s7_client_as_download(s7_client *c, s7_block_type type, uint16_t number, const uint8_t *block,
                                size_t size) {
    if (size && !block) return S7_ERR_ARGUMENT;
    job_args a = {.type = type, .db = number, .in = block, .size = size};
    return start_job(c, S7_OP_DOWNLOAD, run_download, &a);
}
s7_status s7_client_as_copy_ram_to_rom(s7_client *c) {
    job_args a = {0};
    return start_job(c, S7_OP_COPY_RAM_TO_ROM, run_copy_ram_to_rom, &a);
}
s7_status s7_client_as_compress(s7_client *c) {
    job_args a = {0};
    return start_job(c, S7_OP_COMPRESS, run_compress, &a);
}
