/* s7-cli: the command-line contract of s7-lean (docs/CLI.md in gijzelaerr/s7-lean) on the C client. */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s7/client.h"

static const char *usage =
    "usage: s7-cli --host HOST [--port N] [--rack N] [--slot N] [--timeout-ms N] [--allow-write] COMMAND...\n"
    "\n"
    "WARNING: experimental; can change the state of industrial equipment. Use only with an isolated,\n"
    "non-safety-critical controller.\n"
    "\n"
    "commands:\n"
    "  read db DB START SIZE | read (i|q|m) START SIZE\n"
    "  read db DB START --as TYPE | read (i|q|m) START --as TYPE\n"
    "  read c START COUNT | read t START COUNT\n"
    "  state | clock | info | blocks list | blocks info BLOCKTYPE NUMBER\n"
    "  write db DB START HEXBYTES | write (i|q|m) START HEXBYTES   (--allow-write)\n"
    "  write db DB START --as TYPE VALUE | write (i|q|m) START --as TYPE VALUE   (--allow-write)\n"
    "  cpu stop | cpu hot-start | cpu cold-start   (--allow-write)\n"
    "  blocks delete BLOCKTYPE NUMBER   (--allow-write)\n"
    "\n"
    "TYPE: u8 i8 u16 i16 u32 i32 u64 i64 real lreal bit:N\n"
    "BLOCKTYPE: ob db sdb fc sfc fb sfb\n";

static int fail(const char *fmt, const char *detail) {
    fprintf(stderr, "error: ");
    fprintf(stderr, fmt, detail);
    fprintf(stderr, "\n");
    return 1;
}

static int fail_usage(const char *message) {
    fprintf(stderr, "error: %s; usage: s7-cli --host HOST [options] COMMAND... (see --help)\n", message);
    return 1;
}

static bool parse_number(const char *text, uint64_t max, uint64_t *out) {
    int base = 10;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text += 2;
    }
    if (!*text) return false;
    for (const char *p = text; *p; p++) {
        bool ok = base == 16 ? (strchr("0123456789abcdefABCDEF", *p) != NULL) : (*p >= '0' && *p <= '9');
        if (!ok) return false;
    }
    errno = 0;
    unsigned long long v = strtoull(text, NULL, base);
    if (errno || v > max) return false;
    *out = v;
    return true;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* HEXBYTES: upper or lower case, spaces and colons ignored. */
static bool parse_hex(const char *text, uint8_t **out, size_t *size) {
    size_t digits = 0;
    for (const char *p = text; *p; p++) {
        if (*p == ' ' || *p == ':') continue;
        if (hex_value(*p) < 0) return false;
        digits++;
    }
    if (digits % 2) return false;
    *out = malloc(digits / 2 + 1);
    if (!*out) return false;
    size_t n = 0;
    int high = -1;
    for (const char *p = text; *p; p++) {
        if (*p == ' ' || *p == ':') continue;
        int v = hex_value(*p);
        if (high < 0)
            high = v;
        else {
            (*out)[n++] = (uint8_t)(high << 4 | v);
            high = -1;
        }
    }
    *size = n;
    return true;
}

static void print_hex(const uint8_t *data, size_t size) {
    for (size_t i = 0; i < size; i++) printf("%02x", data[i]);
    printf("\n");
}

typedef enum { T_UNSIGNED, T_SIGNED, T_REAL, T_LREAL, T_BIT } type_kind;
typedef struct {
    type_kind kind;
    size_t size;
    unsigned bit;
} value_type;

static bool parse_type(const char *text, value_type *t) {
    static const struct {
        const char *name;
        type_kind kind;
        size_t size;
    } types[] = {{"u8", T_UNSIGNED, 1}, {"i8", T_SIGNED, 1},  {"u16", T_UNSIGNED, 2}, {"i16", T_SIGNED, 2},
                 {"u32", T_UNSIGNED, 4}, {"i32", T_SIGNED, 4}, {"u64", T_UNSIGNED, 8}, {"i64", T_SIGNED, 8},
                 {"real", T_REAL, 4},    {"lreal", T_LREAL, 8}};
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++)
        if (strcmp(text, types[i].name) == 0) {
            *t = (value_type){types[i].kind, types[i].size, 0};
            return true;
        }
    if (strncmp(text, "bit:", 4) == 0) {
        uint64_t bit;
        if (!parse_number(text + 4, 7, &bit)) return false;
        *t = (value_type){T_BIT, 1, (unsigned)bit};
        return true;
    }
    return false;
}

static uint64_t big_endian(const uint8_t *data, size_t size) {
    uint64_t v = 0;
    for (size_t i = 0; i < size; i++) v = v << 8 | data[i];
    return v;
}

static void print_value(const value_type *t, const uint8_t *data) {
    uint64_t raw = big_endian(data, t->size);
    switch (t->kind) {
    case T_UNSIGNED:
        printf("%" PRIu64 "\n", raw);
        break;
    case T_SIGNED: {
        unsigned bits = (unsigned)(t->size * 8);
        int64_t v;
        if (bits < 64 && (raw >> (bits - 1)) & 1)
            v = (int64_t)(raw | ~((UINT64_C(1) << bits) - 1));
        else
            v = (int64_t)raw;
        printf("%" PRId64 "\n", v);
        break;
    }
    case T_REAL: {
        uint32_t w = (uint32_t)raw;
        float f;
        memcpy(&f, &w, 4);
        printf("%f\n", (double)f);
        break;
    }
    case T_LREAL: {
        double d;
        memcpy(&d, &raw, 8);
        printf("%f\n", d);
        break;
    }
    case T_BIT:
        printf("%s\n", (data[0] >> t->bit) & 1 ? "true" : "false");
        break;
    }
}

/* A typed write: integer types only, a decimal VALUE in range. */
static bool encode_value(const value_type *t, const char *text, uint8_t out[8]) {
    if (t->kind != T_UNSIGNED && t->kind != T_SIGNED) return false;
    bool negative = text[0] == '-';
    const char *digits = negative ? text + 1 : text;
    if (!*digits) return false;
    for (const char *p = digits; *p; p++)
        if (*p < '0' || *p > '9') return false;
    errno = 0;
    unsigned long long magnitude = strtoull(digits, NULL, 10);
    if (errno) return false;
    unsigned bits = (unsigned)(t->size * 8);
    uint64_t raw;
    if (t->kind == T_UNSIGNED) {
        if (negative && magnitude != 0) return false;
        if (bits < 64 && magnitude >> bits) return false;
        raw = magnitude;
    } else {
        uint64_t limit = UINT64_C(1) << (bits - 1);
        if (negative ? magnitude > limit : magnitude >= limit) return false;
        raw = negative ? (uint64_t)0 - magnitude : magnitude;
    }
    for (size_t i = 0; i < t->size; i++) out[i] = (uint8_t)(raw >> (8 * (t->size - 1 - i)));
    return true;
}

static bool parse_area(const char *text, s7_area *area) {
    if (strcmp(text, "db") == 0) *area = S7_AREA_DB;
    else if (strcmp(text, "i") == 0) *area = S7_AREA_PE;
    else if (strcmp(text, "q") == 0) *area = S7_AREA_PA;
    else if (strcmp(text, "m") == 0) *area = S7_AREA_MK;
    else return false;
    return true;
}

static bool parse_block_type(const char *text, s7_block_type *type) {
    static const struct {
        const char *name;
        s7_block_type type;
    } types[] = {{"ob", S7_BLOCK_OB}, {"db", S7_BLOCK_DB}, {"sdb", S7_BLOCK_SDB}, {"fc", S7_BLOCK_FC},
                 {"sfc", S7_BLOCK_SFC}, {"fb", S7_BLOCK_FB}, {"sfb", S7_BLOCK_SFB}};
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++)
        if (strcmp(text, types[i].name) == 0) {
            *type = types[i].type;
            return true;
        }
    return false;
}

static int bcd3(uint16_t word) {
    int value = 0;
    for (int shift = 8; shift >= 0; shift -= 4) {
        int digit = (word >> shift) & 0xf;
        if (digit > 9) return -1;
        value = value * 10 + digit;
    }
    return value;
}

typedef struct {
    s7_connect_options options;
    bool allow_write;
    s7_client *client;
} cli;

static int plc_error(cli *c, const char *what, s7_status st) {
    char detail[160];
    if (st == S7_ERR_PLC)
        snprintf(detail, sizeof detail, "%s: the controller refused the request (error 0x%04x)", what,
                 s7_client_last_plc_error(c->client));
    else
        snprintf(detail, sizeof detail, "%s: %s", what, s7_status_string(st));
    return fail("%s", detail);
}

static int connect_client(cli *c) {
    c->client = s7_client_new();
    if (!c->client) return fail("%s", "out of memory");
    s7_status st = s7_client_connect(c->client, &c->options);
    if (st != S7_OK) {
        fprintf(stderr, "error: connection to %s:%u failed: %s\n", c->options.host, c->options.port,
                s7_status_string(st));
        if (c->options.slot != 1) fprintf(stderr, "hint: S7-1200/1500 CPUs are in slot 1: try --slot 1\n");
        return 1;
    }
    return 0;
}

static int cmd_read(cli *c, int argc, char **argv) {
    if (argc < 1) return fail_usage("too few arguments");
    const char *area_word = argv[0];
    if (strcmp(area_word, "c") == 0 || strcmp(area_word, "t") == 0) {
        bool counter = area_word[0] == 'c';
        uint64_t start, count;
        if (argc != 3) return fail_usage("too few arguments");
        if (!parse_number(argv[1], 0xffff, &start) || !parse_number(argv[2], 0xffff, &count))
            return fail("not a number: %s", argv[1]);
        if (connect_client(c)) return 1;
        uint8_t *data = malloc(count * 2 + 1);
        if (!data) return fail("%s", "out of memory");
        s7_status st = counter ? s7_client_ct_read(c->client, (uint32_t)start, (uint32_t)count, data)
                               : s7_client_tm_read(c->client, (uint32_t)start, (uint32_t)count, data);
        if (st != S7_OK) {
            free(data);
            return plc_error(c, "read", st);
        }
        for (uint64_t i = 0; i < count; i++) {
            uint16_t word = (uint16_t)(data[2 * i] << 8 | data[2 * i + 1]);
            uint64_t n = start + i;
            if (counter) {
                int v = bcd3(word);
                if (v < 0) printf("C%" PRIu64 " %04x not BCD\n", n, word);
                else printf("C%" PRIu64 " %04x %d\n", n, word, v);
            } else {
                int v = bcd3(word & 0x0fff);
                static const unsigned bases[] = {10, 100, 1000, 10000};
                unsigned base = bases[(word >> 12) & 3];
                if (v < 0) printf("T%" PRIu64 " %04x not BCD\n", n, word);
                else printf("T%" PRIu64 " %04x %u ms (%d x %u ms)\n", n, word, (unsigned)v * base, v, base);
            }
        }
        free(data);
        return 0;
    }
    s7_area area;
    if (!parse_area(area_word, &area)) return fail("unknown area: %s", area_word);
    int at = 1;
    uint64_t db = 0, start, size = 0;
    if (area == S7_AREA_DB) {
        if (argc < 2) return fail_usage("too few arguments");
        if (!parse_number(argv[1], 0xffff, &db)) return fail("not a number: %s", argv[1]);
        at = 2;
    }
    if (argc != at + 2) return fail_usage(argc < at + 2 ? "too few arguments" : "too many arguments");
    if (!parse_number(argv[at], 0xffffff, &start)) return fail("not a number: %s", argv[at]);
    if (strcmp(argv[at + 1], "--as") == 0) return fail_usage("too few arguments");
    if (!parse_number(argv[at + 1], 0xffffff, &size)) return fail("not a number: %s", argv[at + 1]);
    if (connect_client(c)) return 1;
    uint8_t *data = malloc(size + 1);
    if (!data) return fail("%s", "out of memory");
    s7_status st = s7_client_read_area(c->client, area, (uint16_t)db, (uint32_t)start, S7_WL_BYTE, (uint32_t)size,
                                       data, size);
    if (st == S7_OK) print_hex(data, size);
    free(data);
    return st == S7_OK ? 0 : plc_error(c, "read", st);
}

static int cmd_read_typed(cli *c, s7_area area, uint64_t db, uint64_t start, const char *type_text) {
    value_type t;
    if (!parse_type(type_text, &t)) return fail("unknown type: %s", type_text);
    if (connect_client(c)) return 1;
    uint8_t data[8];
    s7_status st = s7_client_read_area(c->client, area, (uint16_t)db, (uint32_t)start, S7_WL_BYTE, (uint32_t)t.size,
                                       data, t.size);
    if (st != S7_OK) return plc_error(c, "read", st);
    print_value(&t, data);
    return 0;
}

static int cmd_write(cli *c, int argc, char **argv) {
    if (argc < 1) return fail_usage("too few arguments");
    s7_area area;
    if (!parse_area(argv[0], &area)) return fail("unknown area: %s", argv[0]);
    int at = 1;
    uint64_t db = 0, start;
    if (area == S7_AREA_DB) {
        if (argc < 2) return fail_usage("too few arguments");
        if (!parse_number(argv[1], 0xffff, &db)) return fail("not a number: %s", argv[1]);
        at = 2;
    }
    if (argc < at + 2) return fail_usage("too few arguments");
    if (!parse_number(argv[at], 0xffffff, &start)) return fail("not a number: %s", argv[at]);
    uint8_t *data = NULL, typed[8];
    size_t size;
    if (strcmp(argv[at + 1], "--as") == 0) {
        if (argc != at + 4) return fail_usage(argc < at + 4 ? "too few arguments" : "too many arguments");
        value_type t;
        if (!parse_type(argv[at + 2], &t)) return fail("unknown type: %s", argv[at + 2]);
        if (t.kind != T_UNSIGNED && t.kind != T_SIGNED) return fail("typed writes take integer types only: %s", argv[at + 2]);
        if (!encode_value(&t, argv[at + 3], typed)) return fail("value out of range: %s", argv[at + 3]);
        size = t.size;
        data = typed;
    } else {
        if (argc != at + 2) return fail_usage("too many arguments");
        if (!parse_hex(argv[at + 1], &data, &size)) return fail("not hex bytes: %s", argv[at + 1]);
    }
    int rc = connect_client(c);
    if (rc == 0) {
        s7_status st = s7_client_write_area(c->client, area, (uint16_t)db, (uint32_t)start, S7_WL_BYTE, data, size);
        if (st == S7_OK)
            printf("wrote %zu byte(s); the controller acknowledged the write\n", size);
        else
            rc = plc_error(c, "write", st);
    }
    if (data != typed) free(data);
    return rc;
}

static void print_datetime(const s7_datetime *d) {
    printf("%04d-%02d-%02d %02d:%02d:%02d.%03d weekday %d\n", d->year, d->month, d->day, d->hour, d->minute, d->second,
           d->millisecond, d->weekday);
}

static void print_raw(const char *label, const uint8_t *data, size_t size) {
    printf("%s: ", label);
    print_hex(data, size);
}

static int cmd_info(cli *c) {
    if (connect_client(c)) return 1;
    char refused[96] = "";
    s7_order_code order;
    s7_cpu_info cpu;
    s7_cp_info cp;
    s7_protection protection;
    for (int part = 0; part < 4; part++) {
        s7_status st;
        const char *name;
        switch (part) {
        case 0:
            name = "order code";
            st = s7_client_get_order_code(c->client, &order);
            if (st == S7_OK) printf("order code: %s\nfirmware: %u.%u.%u\n", order.code, order.v1, order.v2, order.v3);
            break;
        case 1:
            name = "CPU information";
            st = s7_client_get_cpu_info(c->client, &cpu);
            if (st == S7_OK)
                printf("module type: %s\nserial number: %s\nAS name: %s\ncopyright: %s\nmodule name: %s\n",
                       cpu.module_type_name, cpu.serial_number, cpu.as_name, cpu.copyright, cpu.module_name);
            break;
        case 2:
            name = "CP information";
            st = s7_client_get_cp_info(c->client, &cp);
            if (st == S7_OK)
                printf("max PDU length: %u\nmax connections: %u\nmax MPI rate: %" PRIu32 "\nmax bus rate: %" PRIu32 "\n",
                       cp.max_pdu_length, cp.max_connections, cp.max_mpi_rate, cp.max_bus_rate);
            break;
        default:
            name = "protection";
            st = s7_client_get_protection(c->client, &protection);
            if (st == S7_OK)
                printf("protection: sch_schal %u, sch_par %u, sch_rel %u, bart_sch %u, anl_sch %u\n",
                       protection.sch_schal, protection.sch_par, protection.sch_rel, protection.bart_sch,
                       protection.anl_sch);
            break;
        }
        if (st != S7_OK) {
            if (refused[0]) strncat(refused, ", ", sizeof refused - strlen(refused) - 1);
            strncat(refused, name, sizeof refused - strlen(refused) - 1);
            if (!s7_client_connected(c->client) || st == S7_ERR_PLC) {
                s7_client_disconnect(c->client);
                if (s7_client_connect(c->client, &c->options) != S7_OK) break;
            }
        }
    }
    if (refused[0]) return fail("the controller refused: %s", refused);
    return 0;
}

static int run_command(cli *c, int argc, char **argv) {
    const char *command = argv[0];
    bool mutating = strcmp(command, "write") == 0 || strcmp(command, "cpu") == 0 ||
                    (strcmp(command, "blocks") == 0 && argc > 1 && strcmp(argv[1], "delete") == 0);
    if (mutating && !c->allow_write)
        return fail("%s", "this command can change controller state; repeat it with --allow-write");
    if (strcmp(command, "read") == 0) {
        /* read AREA [DB] START --as TYPE */
        if (argc >= 2) {
            s7_area area;
            bool is_db = strcmp(argv[1], "db") == 0;
            int at = is_db ? 3 : 2;
            if (parse_area(argv[1], &area) && argc > at + 1 && strcmp(argv[at + 1], "--as") == 0) {
                if (argc != at + 3) return fail_usage(argc < at + 3 ? "too few arguments" : "too many arguments");
                uint64_t db = 0, start;
                if (is_db && !parse_number(argv[2], 0xffff, &db)) return fail("not a number: %s", argv[2]);
                if (!parse_number(argv[at], 0xffffff, &start)) return fail("not a number: %s", argv[at]);
                return cmd_read_typed(c, area, db, start, argv[at + 2]);
            }
        }
        return cmd_read(c, argc - 1, argv + 1);
    }
    if (strcmp(command, "write") == 0) return cmd_write(c, argc - 1, argv + 1);
    if (strcmp(command, "state") == 0) {
        if (argc != 1) return fail_usage("too many arguments");
        if (connect_client(c)) return 1;
        s7_cpu_status state;
        s7_status st = s7_client_get_cpu_state(c->client, &state);
        if (st != S7_OK) return plc_error(c, "state", st);
        printf("CpuState.%s\n", state == S7_CPU_STATUS_RUN ? "running" : state == S7_CPU_STATUS_STOP ? "stopped" : "unknown");
        return 0;
    }
    if (strcmp(command, "clock") == 0) {
        if (argc != 1) return fail_usage("too many arguments");
        if (connect_client(c)) return 1;
        s7_datetime d;
        s7_status st = s7_client_get_plc_datetime(c->client, &d);
        if (st != S7_OK) return plc_error(c, "clock", st);
        print_datetime(&d);
        return 0;
    }
    if (strcmp(command, "info") == 0) {
        if (argc != 1) return fail_usage("too many arguments");
        return cmd_info(c);
    }
    if (strcmp(command, "cpu") == 0) {
        if (argc != 2) return fail_usage(argc < 2 ? "too few arguments" : "too many arguments");
        s7_status (*op)(s7_client *);
        const char *ack;
        if (strcmp(argv[1], "stop") == 0) op = s7_client_plc_stop, ack = "stop acknowledged";
        else if (strcmp(argv[1], "hot-start") == 0) op = s7_client_plc_hot_start, ack = "hot start acknowledged";
        else if (strcmp(argv[1], "cold-start") == 0) op = s7_client_plc_cold_start, ack = "cold start acknowledged";
        else return fail_usage("unknown command");
        if (connect_client(c)) return 1;
        s7_status st = op(c->client);
        if (st != S7_OK) return plc_error(c, argv[1], st);
        printf("%s\n", ack);
        return 0;
    }
    if (strcmp(command, "blocks") == 0) {
        if (argc < 2) return fail_usage("too few arguments");
        if (strcmp(argv[1], "list") == 0) {
            if (argc != 2) return fail_usage("too many arguments");
            if (connect_client(c)) return 1;
            s7_block_counts n;
            s7_status st = s7_client_list_blocks(c->client, &n);
            if (st != S7_OK) return plc_error(c, "blocks list", st);
            printf("OB: %u\nFB: %u\nFC: %u\nSFB: %u\nSFC: %u\nDB: %u\nSDB: %u\n", n.ob, n.fb, n.fc, n.sfb, n.sfc, n.db,
                   n.sdb);
            return 0;
        }
        if (strcmp(argv[1], "info") == 0 || strcmp(argv[1], "delete") == 0) {
            if (argc != 4) return fail_usage(argc < 4 ? "too few arguments" : "too many arguments");
            s7_block_type type;
            uint64_t number;
            if (!parse_block_type(argv[2], &type)) return fail("unknown block type: %s", argv[2]);
            if (!parse_number(argv[3], 0xffff, &number)) return fail("not a number: %s", argv[3]);
            if (connect_client(c)) return 1;
            if (argv[1][0] == 'd') {
                s7_status st = s7_client_delete(c->client, type, (uint16_t)number);
                if (st != S7_OK) return plc_error(c, "blocks delete", st);
                printf("block deleted\n");
                return 0;
            }
            s7_block_info info;
            s7_status st = s7_client_get_block_info(c->client, type, (uint16_t)number, &info);
            if (st != S7_OK) return plc_error(c, "blocks info", st);
            printf("number: %u\nblock type (outer byte): %u\nsub block type: %u\nlanguage: %u\nflags: %u\n"
                   "MC7 size: %u\nload size: %" PRIu32 "\nlocal data size: %u\nSBB size: %u\nchecksum: %u\nversion: %u\n",
                   info.number, info.block_type, info.sub_block_type, info.language, info.flags, info.mc7_size,
                   info.load_size, info.local_data_size, info.sbb_size, info.checksum, info.version);
            print_raw("code date (raw)", info.code_date, sizeof info.code_date);
            print_raw("interface date (raw)", info.interface_date, sizeof info.interface_date);
            printf("author: %s\nfamily: %s\nname: %s\n", info.author, info.family, info.header);
            return 0;
        }
        return fail_usage("unknown command");
    }
    return fail_usage("unknown command");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs(usage, stdout);
        return 0;
    }
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            fputs(usage, stdout);
            return 0;
        }
    cli c;
    memset(&c, 0, sizeof c);
    s7_connect_options_init(&c.options);
    int i = 1;
    for (; i < argc && strncmp(argv[i], "--", 2) == 0; i++) {
        const char *option = argv[i];
        if (strcmp(option, "--allow-write") == 0) {
            c.allow_write = true;
            continue;
        }
        if (i + 1 >= argc) return fail_usage("an option is missing its value");
        const char *value = argv[++i];
        uint64_t n;
        if (strcmp(option, "--host") == 0) {
            c.options.host = value;
        } else if (strcmp(option, "--port") == 0) {
            if (!parse_number(value, 65535, &n)) return fail("invalid port: %s", value);
            c.options.port = (uint16_t)n;
        } else if (strcmp(option, "--rack") == 0) {
            if (!parse_number(value, 7, &n)) return fail("invalid rack: %s", value);
            c.options.rack = (uint8_t)n;
        } else if (strcmp(option, "--slot") == 0) {
            if (!parse_number(value, 31, &n)) return fail("invalid slot: %s", value);
            c.options.slot = (uint8_t)n;
        } else if (strcmp(option, "--timeout-ms") == 0) {
            if (!parse_number(value, 3600000, &n) || n == 0) return fail("invalid timeout: %s", value);
            c.options.timeout_ms = (int)n;
        } else {
            return fail_usage("unknown option");
        }
    }
    if (i >= argc) return fail_usage("no command");
    if (!c.options.host) return fail_usage("--host is required");
    int rc = run_command(&c, argc - i, argv + i);
    if (c.client) s7_client_free(c.client);
    fflush(stdout);
    return rc;
}
