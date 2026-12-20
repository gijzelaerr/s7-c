/* The oracle's PPI kinds: frames, the frame reader and exchange over a byte stream, and the S7 requests. */
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "oracle_text.h"
#include "s7/discovery.h"
#include "s7/ppi.h"
#include "s7/server.h"

static char *answer_text(const char *s) {
    text t;
    text_init(&t);
    text_add(&t, s);
    return text_take(&t);
}

static char *reject(void) { return answer_text("reject"); }

/* A port over a byte stream that records what is written. */
typedef struct {
    const uint8_t *data;
    size_t size;
    size_t at;
    text writes;
    size_t write_count;
} stream_port;

static s7_status stream_read(void *context, uint8_t *out, size_t n) {
    stream_port *p = context;
    if (p->size - p->at < n) {
        p->at = p->size;
        return S7_ERR_TIMEOUT;
    }
    memcpy(out, p->data + p->at, n);
    p->at += n;
    return S7_OK;
}

static s7_status stream_write(void *context, const uint8_t *data, size_t n) {
    stream_port *p = context;
    if (p->write_count++) text_add(&p->writes, ",");
    text_hex_or_dash(&p->writes, data, n);
    return S7_OK;
}

static void frame_fields(text *t, const s7_ppi_frame *f) {
    static const char *names[] = {"sc", "sd1", "sd2", "sd3"};
    if (f->type == S7_PPI_SC) {
        text_add(t, "sc - - - -");
        return;
    }
    text_addf(t, "%s %u %u %u ", names[f->type], f->destination, f->source, f->control);
    text_hex_or_dash(t, f->payload, f->payload_size);
}

static char *run_ppiframe(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    s7_ppi_frame f;
    char *answer = NULL;
    if (s7_ppi_decode_frame(data.data, data.size, &f) == S7_OK) {
        text t;
        text_init(&t);
        text_add(&t, "accept ");
        frame_fields(&t, &f);
        answer = text_take(&t);
    }
    bytes_free(&data);
    return answer ? answer : reject();
}

static char *run_ppiread(char **w, size_t n) {
    bytes data;
    if (n != 2 || !parse_hex(w[1], &data)) return reject();
    stream_port p = {data.data, data.size, 0, {0}, 0};
    s7_ppi_port port = {&p, stream_write, stream_read};
    uint8_t raw[S7_PPI_MAX_FRAME];
    size_t raw_size;
    s7_ppi_frame f;
    s7_status st = s7_ppi_read_frame(&port, raw, &raw_size, &f);
    text t;
    text_init(&t);
    text_add(&t, "accept ");
    if (st == S7_OK)
        frame_fields(&t, &f);
    else
        text_add(&t, st == S7_ERR_TIMEOUT ? "error timeout" : "error protocol");
    text_add(&t, " ");
    text_hex_or_dash(&t, data.data + p.at, data.size - p.at);
    bytes_free(&data);
    return text_take(&t);
}

static char *run_ppiencode(char **w, size_t n) {
    uint64_t d, s, c;
    bytes data;
    if (n != 6 || !parse_nat(w[2], &d) || !parse_nat(w[3], &s) || !parse_nat(w[4], &c) || !parse_hex(w[5], &data))
        return reject();
    s7_bytes out = {NULL, 0};
    s7_status st = S7_ERR_RANGE;
    if (d <= S7_PPI_MAX_STATION && s <= S7_PPI_MAX_STATION && c < 256) {
        if (strcmp(w[1], "sd1") == 0)
            st = s7_ppi_encode_sd1((uint8_t)d, (uint8_t)s, (uint8_t)c, &out);
        else if (strcmp(w[1], "sd2") == 0)
            st = s7_ppi_encode_sd2((uint8_t)d, (uint8_t)s, (uint8_t)c, data.data, data.size, &out);
        else if (strcmp(w[1], "sd3") == 0)
            st = s7_ppi_encode_sd3((uint8_t)d, (uint8_t)s, (uint8_t)c, data.data, data.size, &out);
    }
    bytes_free(&data);
    if (st != S7_OK) return reject();
    text t;
    text_init(&t);
    text_add(&t, "accept ");
    text_hex_or_dash(&t, out.data, out.size);
    s7_bytes_free(&out);
    return text_take(&t);
}

static char *run_ppiexchange(char **w, size_t n) {
    uint64_t station, local, retries;
    bytes pdu, stream;
    if (n != 6 || !parse_nat(w[1], &station) || !parse_nat(w[2], &local) || !parse_nat(w[3], &retries)) return reject();
    if (!parse_hex(w[4], &pdu)) return reject();
    if (!parse_hex(w[5], &stream)) {
        bytes_free(&pdu);
        return reject();
    }
    stream_port p = {stream.data, stream.size, 0, {0}, 0};
    text_init(&p.writes);
    s7_ppi_port port = {&p, stream_write, stream_read};
    s7_bytes reply = {NULL, 0};
    s7_status st = S7_ERR_RANGE;
    if (station <= S7_PPI_MAX_STATION && local <= S7_PPI_MAX_STATION) {
        s7_ppi_link link = {(uint8_t)station, (uint8_t)local, (unsigned)(retries > 1000000 ? 1000000 : retries)};
        st = s7_ppi_exchange(&port, &link, pdu.data, pdu.size, &reply);
    }
    text t;
    text_init(&t);
    text_add(&t, "accept ");
    text_add(&t, p.write_count ? p.writes.data : "-");
    text_add(&t, " ");
    switch (st) {
    case S7_OK:
        text_add(&t, "ok:");
        text_hex_or_dash(&t, reply.data, reply.size);
        break;
    case S7_ERR_TIMEOUT: text_add(&t, "connection"); break;
    case S7_ERR_PROTOCOL: text_add(&t, "protocol"); break;
    default: text_add(&t, "value"); break;
    }
    text_add(&t, " ");
    text_hex_or_dash(&t, stream.data + p.at, stream.size - p.at);
    s7_bytes_free(&reply);
    free(text_take(&p.writes));
    bytes_free(&pdu);
    bytes_free(&stream);
    return text_take(&t);
}

static int area_of(const char *s, s7_ppi_area *a) {
    static const char *names[] = {"s", "sm", "ai", "aq", "i", "q", "m", "v", "c", "t"};
    for (int i = 0; i < 10; i++)
        if (strcmp(s, names[i]) == 0) {
            *a = (s7_ppi_area)i;
            return 1;
        }
    return 0;
}

static uint32_t clamp32(uint64_t v) { return v > UINT32_MAX ? UINT32_MAX : (uint32_t)v; }

static char *run_ppireq(char **w, size_t n) {
    uint64_t ref, start, pdu, count;
    s7_ppi_area area;
    if (n != 7 || !parse_nat(w[2], &ref) || !area_of(w[3], &area) || !parse_nat(w[4], &start) ||
        !parse_nat(w[6], &pdu))
        return reject();
    s7_bytes out = {NULL, 0};
    s7_status st = S7_ERR_ARGUMENT;
    if (start > UINT32_MAX) return reject();
    if (strcmp(w[1], "read") == 0 && parse_nat(w[5], &count)) {
        if (count <= UINT32_MAX)
            st = s7_ppi_read_request((uint16_t)ref, area, (uint32_t)start, (uint32_t)count, clamp32(pdu), &out);
    } else if (strcmp(w[1], "write") == 0) {
        bytes data;
        if (parse_hex(w[5], &data)) {
            st = s7_ppi_write_request((uint16_t)ref, area, (uint32_t)start, data.data, data.size, clamp32(pdu), &out);
            bytes_free(&data);
        }
    }
    if (st != S7_OK) return reject();
    text t;
    text_init(&t);
    text_add(&t, "accept ");
    text_hex_or_dash(&t, out.data, out.size);
    s7_bytes_free(&out);
    return text_take(&t);
}

char *run_dcp_kind(char **w, size_t n);

char *run_ppi_kind(char **w, size_t n) {
    const char *kind = w[0];
    if (strcmp(kind, "ppiframe") == 0) return run_ppiframe(w, n);
    if (strcmp(kind, "ppiread") == 0) return run_ppiread(w, n);
    if (strcmp(kind, "ppiencode") == 0) return run_ppiencode(w, n);
    if (strcmp(kind, "ppiexchange") == 0) return run_ppiexchange(w, n);
    if (strcmp(kind, "ppireq") == 0) return run_ppireq(w, n);
    return run_dcp_kind(w, n);
}

static char *run_dcpidentify(char **w, size_t n) {
    bytes dst, src;
    uint64_t xid;
    if (n != 4 || !parse_nat(w[3], &xid)) return reject();
    if (!parse_hex(w[1], &dst)) return reject();
    if (!parse_hex(w[2], &src)) {
        bytes_free(&dst);
        return reject();
    }
    char *answer = NULL;
    s7_bytes out;
    if (dst.size == 6 && src.size == 6 && xid <= UINT32_MAX &&
        s7_dcp_identify_request(dst.data, src.data, (uint32_t)xid, &out) == S7_OK) {
        text t;
        text_init(&t);
        text_add(&t, "accept ");
        text_hex_or_dash(&t, out.data, out.size);
        s7_bytes_free(&out);
        answer = text_take(&t);
    }
    bytes_free(&dst);
    bytes_free(&src);
    return answer ? answer : reject();
}

static char *run_dcpresponse(char **w, size_t n) {
    bytes mac, data;
    uint64_t xid;
    if (n != 4 || !parse_nat(w[2], &xid)) return reject();
    if (!parse_hex(w[1], &mac)) return reject();
    if (!parse_hex(w[3], &data)) {
        bytes_free(&mac);
        return reject();
    }
    /* A MAC that is not 6 bytes, or an xid past 32 bits, matches no response. */
    int matchable = mac.size == 6 && xid <= UINT32_MAX;
    static const uint8_t none[6] = {0};
    s7_dcp_device d;
    bool mine;
    s7_status st = s7_dcp_parse_response(matchable ? mac.data : none, (uint32_t)xid, data.data, data.size, &d, &mine);
    if (st == S7_OK && mine && !matchable) mine = false;
    char *answer = NULL;
    if (st == S7_OK && !mine)
        answer = answer_text("accept ignored");
    else if (st == S7_OK) {
        text t;
        text_init(&t);
        text_add(&t, "accept device ");
        text_hex_or_dash(&t, d.name, d.name_size);
        text_add(&t, " ");
        text_hex_or_dash(&t, d.ip, d.has_ip ? 4 : 0);
        text_add(&t, " ");
        text_hex_or_dash(&t, d.netmask, d.has_ip ? 4 : 0);
        text_add(&t, " ");
        text_hex_or_dash(&t, d.gateway, d.has_ip ? 4 : 0);
        text_add(&t, " ");
        text_hex_or_dash(&t, d.family, d.family_size);
        text_add(&t, " ");
        text_hex_or_dash(&t, d.mac, 6);
        answer = text_take(&t);
    }
    bytes_free(&mac);
    bytes_free(&data);
    return answer ? answer : reject();
}

static char *run_server(char **w, size_t n, int session);

char *run_dcp_kind(char **w, size_t n) {
    if (strcmp(w[0], "dcpidentify") == 0) return run_dcpidentify(w, n);
    if (strcmp(w[0], "dcpresponse") == 0) return run_dcpresponse(w, n);
    if (strcmp(w[0], "serverjob") == 0) return run_server(w, n, 0);
    if (strcmp(w[0], "serversession") == 0) return run_server(w, n, 1);
    return NULL;
}

/* ---- server ---- */


static int parse_areas(char *text_areas, s7_server_core *core) {
    if (strcmp(text_areas, "-") == 0) return 1;
    size_t count = 1;
    for (const char *p = text_areas; *p; p++) count += *p == ',';
    char **parts = malloc(sizeof *parts * count);
    if (!parts) abort();
    split_on(text_areas, ',', parts, count);
    int ok = 1;
    for (size_t i = 0; i < count && ok; i++) {
        char *f[5];
        uint64_t code, index;
        bytes data;
        ok = split_on(parts[i], '.', f, 4) == 4 && parse_nat(f[0], &code) && parse_nat(f[1], &index) &&
             index <= UINT32_MAX && parse_hex(f[3], &data);
        if (ok) {
            ok = s7_server_core_register(core, (uint8_t)code, (uint32_t)index, data.data, data.size,
                                         strcmp(f[2], "1") == 0) == S7_OK;
            bytes_free(&data);
        }
    }
    free(parts);
    return ok;
}

static int parse_clock(char *s, s7_server_clock *c) {
    char *f[9];
    uint64_t v[8];
    if (split_on(s, '.', f, 8) != 8) return 0;
    for (int i = 0; i < 8; i++)
        if (!parse_nat(f[i], &v[i]) || v[i] > UINT32_MAX) return 0;
    *c = (s7_server_clock){(uint32_t)v[0], (uint32_t)v[1], (uint32_t)v[2], (uint32_t)v[3],
                           (uint32_t)v[4], (uint32_t)v[5], (uint32_t)v[6], (uint32_t)v[7]};
    return 1;
}

static void show_state(text *t, const s7_server_core *core) {
    text_addf(t, " %u ", core->cpu);
    if (core->area_count == 0) text_add(t, "-");
    for (size_t i = 0; i < core->area_count; i++) {
        const s7_server_area *a = &core->areas[i];
        text_addf(t, "%s%u.%" PRIu32 ".%d.", i ? "," : "", a->code, a->index, a->read_only ? 1 : 0);
        text_hex_or_dash(t, a->data, a->size);
    }
}

static char *run_server(char **w, size_t n, int session) {
    uint64_t cpu;
    s7_server_clock clock;
    if (n != 5 || !parse_nat(w[1], &cpu) || !parse_clock(w[2], &clock)) return reject();
    s7_server_core core;
    s7_server_core_init(&core, (uint8_t)cpu);
    s7_server_session *s = s7_server_session_new();
    if (!s) abort();
    char *answer = NULL;
    if (parse_areas(w[3], &core)) {
        text t;
        text_init(&t);
        text_add(&t, "accept ");
        int ok = 1;
        if (session) {
            bytes stream;
            ok = parse_hex(w[4], &stream);
            if (ok) {
                s7_bytes out = {NULL, 0};
                bool closed;
                if (s7_server_session_feed(&core, s, &clock, stream.data, stream.size, &out, &closed) != S7_OK) abort();
                text_hex_or_dash(&t, out.data, out.size);
                s7_bytes_free(&out);
                bytes_free(&stream);
            }
        } else {
            size_t count = 1;
            for (const char *p = w[4]; *p; p++) count += *p == ',';
            char **parts = malloc(sizeof *parts * count);
            bytes *pdus = calloc(count, sizeof *pdus);
            if (!parts || !pdus) abort();
            split_on(w[4], ',', parts, count);
            for (size_t i = 0; i < count && ok; i++) ok = parse_hex(parts[i], &pdus[i]);
            for (size_t i = 0; i < count && ok; i++) {
                s7_bytes frames[2];
                size_t fc;
                if (s7_server_serve(&core, s, &clock, pdus[i].data, pdus[i].size, frames, &fc) != S7_OK) abort();
                if (i) text_add(&t, ";");
                if (fc == 0) text_add(&t, "-");
                for (size_t j = 0; j < fc; j++) {
                    if (j) text_add(&t, "+");
                    text_hex_or_dash(&t, frames[j].data, frames[j].size);
                    s7_bytes_free(&frames[j]);
                }
            }
            for (size_t i = 0; i < count; i++) bytes_free(&pdus[i]);
            free(pdus);
            free(parts);
        }
        if (ok) show_state(&t, &core);
        char *result = text_take(&t);
        if (ok)
            answer = result;
        else
            free(result);
    }
    s7_server_session_free(s);
    s7_server_core_free(&core);
    return answer ? answer : reject();
}
