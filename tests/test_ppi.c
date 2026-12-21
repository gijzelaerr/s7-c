/* The PPI client against a simulated S7-200: the station acknowledges requests with SC, answers polls with
   the server core's reply in an SD2 frame. In memory everywhere; on Linux and macOS also over a
   pseudo-terminal through the serial port code. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/ppi_client.h"
#include "s7/protocol.h"
#include "s7/server.h"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                   \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

/* The station: bytes the master wrote are parsed frame by frame; answers queue up for the master to read. */
typedef struct {
    s7_server_core core;
    s7_server_session *session;
    uint8_t station;
    uint8_t out[4096];
    size_t out_head, out_tail;
    uint8_t in[512];
    size_t in_size;
    s7_bytes pending; /* the reply to hand over at the next poll */
    unsigned drop_acks;  /* acknowledgements to swallow (tests the resend) */
} station;

static void queue(station *s, const uint8_t *data, size_t size) {
    memcpy(s->out + s->out_tail, data, size);
    s->out_tail += size;
}

static void handle_frame(station *s, const s7_ppi_frame *f) {
    static const s7_server_clock clock = {2024, 1, 2, 3, 4, 5, 0, 3};
    if (f->type == S7_PPI_SD2 && f->control == 0x6C) {
        if (s->drop_acks) {
            s->drop_acks--;
            return;
        }
        s7_bytes frames[2];
        size_t count = 0;
        s7_bytes_free(&s->pending);
        if (s7_server_serve(&s->core, s->session, &clock, f->payload, f->payload_size, frames, &count) == S7_OK &&
            count > 0) {
            s->pending = frames[0];
            if (count > 1) s7_bytes_free(&frames[1]);
        }
        const uint8_t sc = 0xE5;
        queue(s, &sc, 1);
    } else if (f->type == S7_PPI_SD1) {
        if (!s->pending.size) {
            const uint8_t sc = 0xE5;
            queue(s, &sc, 1);
            return;
        }
        s7_bytes answer;
        if (s7_ppi_encode_sd2(f->source, s->station, 0x08, s->pending.data, s->pending.size, &answer) == S7_OK) {
            queue(s, answer.data, answer.size);
            s7_bytes_free(&answer);
        }
        s7_bytes_free(&s->pending);
    }
}

/* Feed bytes the master wrote; frames are complete once their length is known. */
static void station_feed(station *s, const uint8_t *data, size_t size) {
    memcpy(s->in + s->in_size, data, size);
    s->in_size += size;
    for (;;) {
        size_t need = 0;
        if (s->in_size == 0) return;
        if (s->in[0] == 0x10) need = 6;
        else if (s->in[0] == 0x68 && s->in_size >= 2) need = (size_t)s->in[1] + 6;
        else if (s->in[0] == 0xA2) need = 14;
        else if (s->in[0] != 0x68) {
            s->in_size = 0;
            return;
        }
        if (need == 0 || s->in_size < need) return;
        s7_ppi_frame f;
        if (s7_ppi_decode_frame(s->in, need, &f) == S7_OK && f.destination == s->station) handle_frame(s, &f);
        memmove(s->in, s->in + need, s->in_size - need);
        s->in_size -= need;
    }
}

static s7_status mem_write(void *context, const uint8_t *data, size_t size) {
    station_feed(context, data, size);
    return S7_OK;
}

static s7_status mem_read(void *context, uint8_t *data, size_t size) {
    station *s = context;
    if (s->out_tail - s->out_head < size) {
        s->out_head = s->out_tail;
        return S7_ERR_TIMEOUT;
    }
    memcpy(data, s->out + s->out_head, size);
    s->out_head += size;
    if (s->out_head == s->out_tail) s->out_head = s->out_tail = 0;
    return S7_OK;
}

static void station_init(station *s) {
    memset(s, 0, sizeof *s);
    s->station = 2;
    s7_server_core_init(&s->core, S7_SERVER_CPU_RUN);
    uint8_t v[512];
    for (size_t i = 0; i < sizeof v; i++) v[i] = (uint8_t)i;
    s7_server_core_register(&s->core, S7_AREA_DB, 1, v, sizeof v, false);
    uint8_t zeros[64] = {0};
    s7_server_core_register(&s->core, S7_AREA_MK, 0, zeros, sizeof zeros, false);
    s->session = s7_server_session_new();
}

static void station_free(station *s) {
    s7_bytes_free(&s->pending);
    s7_server_session_free(s->session);
    s7_server_core_free(&s->core);
}

static void exercise(s7_ppi_client *c) {
    CHECK(s7_ppi_client_connect(c) == S7_OK);
    CHECK(s7_ppi_client_pdu_length(c) == 240);
    uint8_t got[16];
    CHECK(s7_ppi_client_v_read(c, 100, got, 4) == S7_OK);
    CHECK(got[0] == 100 && got[3] == 103);
    const uint8_t data[3] = {0xca, 0xfe, 0x01};
    CHECK(s7_ppi_client_v_write(c, 10, data, 3) == S7_OK);
    CHECK(s7_ppi_client_v_read(c, 9, got, 5) == S7_OK);
    CHECK(got[0] == 9 && got[1] == 0xca && got[3] == 0x01 && got[4] == 13);
    CHECK(s7_ppi_client_write_area(c, S7_PPI_AREA_M, 4, data, 2) == S7_OK);
    CHECK(s7_ppi_client_read_area(c, S7_PPI_AREA_M, 4, 2, got) == S7_OK && got[0] == 0xca && got[1] == 0xfe);
    /* Out of the area: the station refuses. */
    CHECK(s7_ppi_client_v_read(c, 510, got, 4) == S7_ERR_PLC);
    /* Larger than one PDU, or an odd number of bytes of 16-bit items. */
    uint8_t *large = calloc(300, 1);
    CHECK(s7_ppi_client_v_read(c, 0, large, 223) == S7_ERR_RANGE);
    free(large);
    CHECK(s7_ppi_client_write_area(c, S7_PPI_AREA_AQ, 0, data, 3) == S7_ERR_ARGUMENT);
}

static void test_memory(void) {
    station s;
    station_init(&s);
    s7_ppi_port port = {&s, mem_write, mem_read};
    s7_ppi_client *c = s7_ppi_client_new(&port, 2, 0, 3);
    uint8_t got[4];
    CHECK(s7_ppi_client_v_read(c, 0, got, 1) == S7_ERR_NOT_CONNECTED);
    exercise(c);
    /* A lost acknowledgement: the request is sent again. */
    s.drop_acks = 1;
    CHECK(s7_ppi_client_v_read(c, 7, got, 1) == S7_OK && got[0] == 7);
    /* A station that never answers. */
    s.drop_acks = 10;
    CHECK(s7_ppi_client_v_read(c, 7, got, 1) == S7_ERR_TIMEOUT);
    s7_ppi_client_free(c);
    station_free(&s);
}

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <termios.h>
#include <unistd.h>

typedef struct {
    station s;
    int master;
    _Atomic int stop;
} pty_station;

static void *pty_loop(void *argument) {
    pty_station *p = argument;
    uint8_t buffer[512];
    while (!p->stop) {
        struct pollfd fd = {p->master, POLLIN, 0};
        if (poll(&fd, 1, 20) <= 0) continue;
        ssize_t n = read(p->master, buffer, sizeof buffer);
        if (n <= 0) continue;
        station_feed(&p->s, buffer, (size_t)n);
        if (p->s.out_tail > p->s.out_head) {
            ssize_t w = write(p->master, p->s.out + p->s.out_head, p->s.out_tail - p->s.out_head);
            (void)w;
            p->s.out_head = p->s.out_tail = 0;
        }
    }
    return NULL;
}

static void test_pty(void) {
    pty_station p;
    station_init(&p.s);
    p.stop = 0;
    p.master = posix_openpt(O_RDWR | O_NOCTTY);
    if (p.master < 0 || grantpt(p.master) != 0 || unlockpt(p.master) != 0) {
        fprintf(stderr, "no pseudo-terminal; skipping the serial test\n");
        station_free(&p.s);
        return;
    }
    struct termios t;
    tcgetattr(p.master, &t);
    cfmakeraw(&t);
    tcsetattr(p.master, TCSANOW, &t);
    const char *name = ptsname(p.master);
    s7_serial *serial = NULL;
    CHECK(name && s7_serial_open(name, 9600, 500, &serial) == S7_OK);
    if (serial) {
        pthread_t thread;
        pthread_create(&thread, NULL, pty_loop, &p);
        s7_ppi_port port = s7_serial_port(serial);
        s7_ppi_client *c = s7_ppi_client_new(&port, 2, 0, 3);
        exercise(c);
        s7_ppi_client_free(c);
        p.stop = 1;
        pthread_join(thread, NULL);
        s7_serial_close(serial);
    }
    CHECK(s7_serial_open(name, 12345, 500, &serial) == S7_ERR_ARGUMENT);
    close(p.master);
    station_free(&p.s);
}
#endif

int main(void) {
    test_memory();
#ifndef _WIN32
    test_pty();
#endif
    s7_serial *serial;
    CHECK(s7_serial_open("/nonexistent/port", 9600, 100, &serial) == S7_ERR_IO);
    if (failures) return 1;
    printf("PPI tests passed\n");
    return 0;
}
