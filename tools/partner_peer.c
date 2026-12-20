/* s7-partner-peer: a C partner for the interoperability test (integration/partner_interop.py).
   Usage: s7-partner-peer passive | s7-partner-peer active PORT
   The passive peer prints "PORT <n>" when it listens. Once connected, the peer echoes one BSEND block
   (r_id + 1) and one USEND frame (r_id + 1, blocks in reverse order), then exits with 0. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/partner_io.h"

static int fail(const char *what, s7_status st) {
    fprintf(stderr, "error: %s: %s\n", what, s7_status_string(st));
    return 1;
}

int main(int argc, char **argv) {
    bool active = argc == 3 && strcmp(argv[1], "active") == 0;
    if (!active && !(argc == 2 && strcmp(argv[1], "passive") == 0)) {
        fprintf(stderr, "usage: s7-partner-peer passive | s7-partner-peer active PORT\n");
        return 2;
    }
    s7_partner_options o;
    s7_partner_options_init(&o);
    o.port = active ? (uint16_t)atoi(argv[2]) : 0;
    o.timeout_ms = 10000;
    s7_partner *p = s7_partner_new(active, &o);
    if (!p) return 1;
    s7_status st = s7_partner_start(p, "127.0.0.1", "127.0.0.1");
    if (st != S7_OK) return fail("start", st);
    if (!active) {
        printf("PORT %u\n", s7_partner_listen_port(p));
        fflush(stdout);
        st = s7_partner_wait_connected(p, 20000);
        if (st != S7_OK) return fail("accept", st);
    }
    s7_partner_data d;
    st = s7_partner_b_recv(p, 20000, &d);
    if (st != S7_OK) return fail("b_recv", st);
    if (d.count != 0) return fail("expected a BSEND block", S7_ERR_PROTOCOL);
    st = s7_partner_b_send(p, d.r_id + 1, d.items[0].data, d.items[0].size);
    s7_partner_data_free(&d);
    if (st != S7_OK) return fail("b_send", st);
    st = s7_partner_b_recv(p, 20000, &d);
    if (st != S7_OK) return fail("b_recv (usend)", st);
    if (d.count == 0) return fail("expected a USEND frame", S7_ERR_PROTOCOL);
    const uint8_t *items[S7_USEND_MAX_ITEMS];
    size_t sizes[S7_USEND_MAX_ITEMS];
    for (size_t i = 0; i < d.count; i++) {
        items[i] = d.items[d.count - 1 - i].data;
        sizes[i] = d.items[d.count - 1 - i].size;
    }
    st = s7_partner_u_send(p, d.r_id + 1, items, sizes, d.count);
    s7_partner_data_free(&d);
    if (st != S7_OK) return fail("u_send", st);
    /* Give the peer time to read the last frame before the connection closes. */
    s7_partner_data none;
    (void)s7_partner_b_recv(p, 1000, &none);
    s7_partner_free(p);
    printf("done\n");
    return 0;
}
