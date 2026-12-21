/* Native Snap7 compatibility check: s7-c's client against Snap7's server and s7-c's server, Snap7's client against
   both, and Partner BSEND/BRECV between s7-c and Snap7 both ways. Prints one line per check:
   "<suite>\t<operation>\t<server or pairing>\t<result>". `clients` and `partners` run in separate processes: a
   passive Snap7 partner refuses connections in a process that ran a Snap7 server on the same address before. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

extern "C" {
typedef void (*report_fn)(const char *op, const char *result);
void s7c_client_suite(uint16_t, report_fn);
uint16_t s7c_server_start(void);
void s7c_server_stop(void);
int s7c_partner_start(int, uint16_t, uint16_t, uint16_t);
int s7c_partner_wait(void);
int s7c_partner_send(uint32_t, const uint8_t *, size_t);
long s7c_partner_recv(uint32_t *, uint8_t *, size_t);
void s7c_partner_stop(void);
void snap7_client_suite(uint16_t, report_fn);
int snap7_server_start(uint16_t);
void snap7_server_stop(void);
int snap7_partner_start(int, uint16_t, uint16_t, uint16_t);
int snap7_partner_connected(void);
int snap7_partner_send(uint32_t, const uint8_t *, int);
int snap7_partner_recv(uint32_t *, uint8_t *, int *);
void snap7_partner_stop(void);
int s7c_pg_block_info(const uint8_t *, size_t, char *, size_t);
int snap7_pg_block_info(const unsigned char *, int, char *, size_t);
}

/* Offline block info (Cli_GetPgBlockInfo): s7-c and Snap7 must accept the same blocks and read the same fields. */
static void blocks() {
    struct Case {
        const char *name;
        std::vector<uint8_t> bytes;
    };
    auto block = [](size_t mc7, size_t extra, const char *author, const char *family, const char *header) {
        std::vector<uint8_t> b(36 + mc7 + 56 + extra);
        size_t n = b.size();
        b[0] = 0x70; b[1] = 0x70; b[2] = 1; b[3] = 0x21; b[4] = 5; b[5] = 0x0A; b[6] = 0x01; b[7] = 0x2C;
        b[8] = (uint8_t)(n >> 24); b[9] = (uint8_t)(n >> 16); b[10] = (uint8_t)(n >> 8); b[11] = (uint8_t)n;
        b[16] = 0x01; b[17] = 0x02; b[18] = 0x03; b[19] = 0x04; b[20] = 0x22; b[21] = 0x2D; b[26] = 0x0F; b[27] = 0xA0;
        b[29] = 20; b[33] = 8; b[34] = (uint8_t)(mc7 >> 8); b[35] = (uint8_t)mc7;
        for (size_t i = 0; i < mc7; i++) b[36 + i] = (uint8_t)(0xA0 + i);
        uint8_t* f = b.data() + n - 56;
        memcpy(f + 20, author, strlen(author)); memcpy(f + 28, family, strlen(family)); memcpy(f + 36, header, strlen(header));
        f[44] = 0x11; f[46] = 0xBE; f[47] = 0xEF;
        return b;
    };
    std::vector<Case> cases = {
        {"DB300, 16 B code, names", block(16, 0, "AUTHOR", "FAMILY", "MYDB")},
        {"DB300, full 8-char names", block(4, 0, "ABCDEFGH", "IJKLMNOP", "QRSTUVWX")},
        {"DB300, spaces in names", block(4, 0, "A B     ", "F  ", "H")},
        {"DB300, no code", block(0, 0, "", "", "")},
        {"DB300, 7 bytes after the footer", block(4, 7, "AUTHOR", "", "")},
    };
    std::vector<uint8_t> wrong_size = block(4, 0, "A", "", "");
    wrong_size.push_back(0);
    cases.push_back({"load size not the block's size", wrong_size});
    std::vector<uint8_t> into_footer = block(4, 0, "A", "", "");
    into_footer[35] = 60;
    cases.push_back({"code runs into the footer", into_footer});
    std::vector<uint8_t> no_footer = block(4, 0, "A", "", "");
    no_footer[35] = (uint8_t)(no_footer.size() - 36);
    cases.push_back({"code fills the block", no_footer});
    for (const Case& c : cases) {
        char ours[512], theirs[512];
        s7c_pg_block_info(c.bytes.data(), c.bytes.size(), ours, sizeof ours);
        snap7_pg_block_info(c.bytes.data(), (int)c.bytes.size(), theirs, sizeof theirs);
        if (!strcmp(ours, theirs))
            printf("blocks\tpg_block_info: %s\ts7-c and Snap7\tOK (%s)\n", c.name, ours);
        else
            printf("blocks\tpg_block_info: %s\ts7-c and Snap7\tFAIL s7-c %s, Snap7 %s\n", c.name, ours, theirs);
    }
    fflush(stdout);
}

static const char *suite_name, *server_name;
static void report(const char *op, const char *result) {
    printf("%s\t%s\t%s\t%s\n", suite_name, op, server_name, result);
    fflush(stdout);
}

static void run_suite(const char *suite, void (*fn)(uint16_t, report_fn), uint16_t snap7_port) {
    suite_name = suite;
    if (snap7_server_start(snap7_port) != 0) {
        printf("%s\tstart Snap7 server\tSnap7 server\tFAIL\n", suite);
    } else {
        server_name = "Snap7 server";
        fn(snap7_port, report);
        snap7_server_stop();
    }
    uint16_t port = s7c_server_start();
    if (!port) {
        printf("%s\tstart s7-c server\ts7-c server\tFAIL\n", suite);
        return;
    }
    server_name = "s7-c server";
    fn(port, report);
    s7c_server_stop();
}

static void partners(uint16_t passive_port) {
    std::vector<uint8_t> block(3000);
    for (size_t i = 0; i < block.size(); i++) block[i] = (uint8_t)(i * 31);
    for (int s7c_active = 0; s7c_active < 2; s7c_active++) {
        /* A passive Snap7 partner always listens on port 102 (s7_partner.cpp ignores its LocalPort). */
        const char *pairing = s7c_active ? "s7-c active, Snap7 passive" : "s7-c passive, Snap7 active";
        int ok;
        if (s7c_active) {
            ok = snap7_partner_start(0, 102, 0x0102, 0x0100) == 0;
            usleep(300000);
            ok = ok && s7c_partner_start(1, 102, 0x0100, 0x0102);
        } else {
            ok = s7c_partner_start(0, passive_port, 0x0102, 0x0100);
            usleep(300000);
            ok = ok && snap7_partner_start(1, passive_port, 0x0100, 0x0102) == 0;
        }
        ok = ok && s7c_partner_wait() && snap7_partner_connected();
        printf("partner\tconnect\t%s\t%s\n", pairing, ok ? "OK" : "FAIL");
        if (ok) {
            static uint8_t out[70000];
            int n = sizeof out, sent = 0, snap7_sent = -1;
            uint32_t rid = 0;
            std::thread send([&] { sent = s7c_partner_send(7, block.data(), block.size()); });
            int received = snap7_partner_recv(&rid, out, &n);
            send.join();
            bool same = sent && received == 0 && n == (int)block.size() && rid == 7 && !memcmp(out, block.data(), n);
            printf("partner\tBSEND s7-c to Snap7 (3000 B)\t%s\t%s\n", pairing, same ? "OK" : "FAIL");
            rid = 0;
            std::thread send2([&] { snap7_sent = snap7_partner_send(9, block.data(), (int)block.size()); });
            long m = s7c_partner_recv(&rid, out, sizeof out);
            send2.join();
            same = snap7_sent == 0 && m == (long)block.size() && rid == 9 && !memcmp(out, block.data(), (size_t)m);
            printf("partner\tBSEND Snap7 to s7-c (3000 B)\t%s\t%s\n", pairing, same ? "OK" : "FAIL");
        }
        fflush(stdout);
        s7c_partner_stop();
        snap7_partner_stop();
    }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: snap7-compat clients|partners PORT\n");
        return 2;
    }
    uint16_t port = (uint16_t)atoi(argv[2]);
    if (!strcmp(argv[1], "clients")) {
        run_suite("s7-c client", s7c_client_suite, port);
        run_suite("Snap7 client", snap7_client_suite, port);
        blocks();
    } else {
        partners(port);
    }
    return 0;
}
