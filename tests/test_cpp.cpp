// The C++17 wrapper: server, client, LOGO!, partner and discovery through the classes, and exceptions.
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

#include "s7/s7.hpp"

static int failures;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                              \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

template <typename F>
static s7_status throws(F&& f) {
    try {
        f();
    } catch (const s7::Error& e) {
        return e.status();
    }
    return S7_OK;
}

static void test_client_server() {
    s7::Server server;
    s7::Bytes db1(64);
    for (std::size_t i = 0; i < db1.size(); i++) db1[i] = static_cast<std::uint8_t>(i);
    server.register_area(S7_AREA_DB, 1, db1);
    server.register_area(S7_AREA_DB, 2, 8, true);
    server.register_area(S7_AREA_MK, 0, 32);
    server.register_area(S7_AREA_CT, 0, 32);
    std::uint16_t port = server.start("127.0.0.1", 0);
    CHECK(port != 0 && server.running());

    s7::Client client;
    CHECK(throws([&] { client.db_read(1, 0, 1); }) == S7_ERR_NOT_CONNECTED);
    s7::ConnectOptions options;
    options.host = "127.0.0.1";
    options.port = port;
    client.connect(options);
    CHECK(client.connected() && client.pdu_length() == 480);
    CHECK(client.db_read(1, 4, 3) == (s7::Bytes{4, 5, 6}));
    client.db_write(1, 0, {0xaa, 0xbb});
    CHECK(server.read_area(S7_AREA_DB, 1, 0, 2) == (s7::Bytes{0xaa, 0xbb}));
    server.write_area(S7_AREA_MK, 0, 3, {0x11});
    CHECK(client.mb_read(3, 1) == s7::Bytes{0x11});
    client.ct_write(2, {0x00, 0x42});
    CHECK(client.ct_read(2, 1) == (s7::Bytes{0x00, 0x42}));
    CHECK(client.read_area(S7_AREA_MK, 0, 3 * 8 + 4, 1, S7_WL_BIT) == s7::Bytes{1});

    std::vector<s7::MultiItem> items(2);
    items[0].area = S7_AREA_DB;
    items[0].db_number = 1;
    items[0].start = 10;
    items[0].size = 2;
    items[1].area = S7_AREA_MK;
    items[1].start = 3;
    items[1].size = 1;
    client.read_multi(items);
    CHECK(items[0].data == (s7::Bytes{10, 11}) && items[1].data == s7::Bytes{0x11});

    client.write_tag("DB1.DBW20:INT", {[] {
                         s7_value v{};
                         v.kind = S7_VALUE_SIGNED;
                         v.i = -2;
                         return v;
                     }()});
    s7::TagValues values = client.read_tag("DB1.DBW20:INT");
    CHECK(values.size() == 1 && values[0].i == -2);

    /* A refusal carries the PLC's code. */
    try {
        client.db_write(2, 0, {1});
        CHECK(false);
    } catch (const s7::Error& e) {
        CHECK(e.status() == S7_ERR_PLC);
        CHECK(std::string(e.what()).find("db_write") != std::string::npos);
    }
    CHECK(throws([&] { client.db_read(9, 0, 1); }) == S7_ERR_PLC);

    /* Typed DB access and forcing. */
    client.db_write_dint(1, 24, -100000);
    CHECK(client.db_read_dint(1, 24) == -100000);
    client.db_write_lreal(1, 28, -2.25);
    CHECK(client.db_read_lreal(1, 28) == -2.25);
    client.db_write_bool(1, 36, 3, true);
    CHECK(client.db_read_bool(1, 36, 3) && client.db_read_byte(1, 36) == (36 | 8));
    client.db_write_string(1, 40, "hi", 4);
    CHECK(client.db_read_string(1, 40) == "hi");
    client.db_write_wstring(1, 46, u"\u03A9", 2);
    CHECK(client.db_read_wstring(1, 46) == u"\u03A9");
    CHECK(throws([&] { client.db_write_string(1, 40, "too long", 4); }) == S7_ERR_ARGUMENT);
    CHECK(throws([&] { client.force_bit(S7_AREA_DB, 0, 0, true); }) == S7_ERR_ARGUMENT);
    CHECK(throws([&] { client.read_process_image_partitions(); }) == S7_ERR_PLC);

    CHECK(client.get_cpu_state() == S7_CPU_STATUS_RUN);
    client.plc_stop();
    CHECK(server.cpu_state() == S7_SERVER_CPU_STOP);
    client.plc_hot_start();
    CHECK(std::strncmp(client.get_order_code().code, "6ES7", 4) == 0);
    CHECK(!client.read_szl_list().empty());
    CHECK(client.list_blocks().db >= 2);
    CHECK(client.get_block_info(S7_BLOCK_DB, 1).number == 1);
    CHECK(client.db_get(1, 64).size() == 64);

    // Snap7's extras: offline block info, asynchronous jobs, events, masks and the rw callback
    s7_block_info info = s7::pg_block_info(client.full_upload(S7_BLOCK_DB, 1));
    CHECK(info.number == 1 && info.mc7_size > 0);
    CHECK(throws([&] { s7::pg_block_info(s7::Bytes(40)); }) == S7_ERR_MALFORMED);
    int completions = 0;
    client.set_as_callback([&](s7_client_op op, s7_status status) { completions += op == S7_OP_READ_AREA && !status; });
    s7::Bytes async_out;
    client.as_db_read(1, 4, 3, async_out);
    client.wait_as_completion(5000);
    CHECK(async_out == (s7::Bytes{4, 5, 6}) && completions == 1 && client.exec_time() >= 0);
    client.set_as_callback(nullptr);
    int writes = 0;
    server.set_events_callback([&](const s7_server_event& e) { writes += e.code == S7_EVC_DATA_WRITE; });
    client.db_write(1, 60, s7::Bytes{1});
    CHECK(writes == 1);
    server.set_mask(S7_MASK_EVENT, 0);
    client.db_write(1, 60, s7::Bytes{1});
    CHECK(writes == 1 && server.get_mask(S7_MASK_EVENT) == 0);
    server.set_mask(S7_MASK_EVENT, 0xFFFFFFFFu);
    server.set_events_callback(nullptr);
    server.clear_events();
    client.db_read(1, 0, 1);
    auto picked = server.pick_event();
    CHECK(picked && s7::Server::event_text(*picked) == "Read operation completed");
    server.set_rw_area_callback([](std::uint32_t, const s7_server_access& a, std::uint8_t* data) {
        if (!a.write) std::memset(data, 0x77, a.size);
        return true;
    });
    CHECK(client.db_read(42, 0, 2) == (s7::Bytes{0x77, 0x77}));
    server.set_rw_area_callback(nullptr);
    server.lock_area(S7_AREA_DB, 1);
    server.unlock_area(S7_AREA_DB, 1);

    client.logo_connect("127.0.0.1", 0x1000, 0x2000, port);
    client.logo_write("VW30", 1234);
    CHECK(client.logo_read("VW30") == 1234);
    CHECK(throws([&] { client.logo_read("nonsense"); }) != S7_OK);
    client.disconnect();
    server.stop();
    CHECK(!server.running());
}

static void test_partner() {
    s7_partner_options o = s7::Partner::default_options();
    o.port = 0;
    s7::Partner passive(false, &o);
    passive.start("127.0.0.1");
    o.port = passive.listen_port();
    s7::Partner active(true, &o);
    active.start("", "127.0.0.1");
    CHECK(passive.wait_connected(5000));
    int callbacks = 0;
    passive.on_receive([&](const s7::PartnerData& d) { callbacks += d.usend ? 0 : 1; });
    passive.as_b_recv();
    active.b_send(5, s7::Bytes(1000, 0x5a));
    auto got = passive.wait_as_b_recv(5000);
    CHECK(got && !got->usend && got->r_id == 5 && got->items.at(0) == s7::Bytes(1000, 0x5a));
    CHECK(callbacks == 1);
    active.u_send(6, {{1}, {2, 3}});
    got = passive.b_recv(5000);
    CHECK(got && got->usend && got->items.size() == 2 && got->items[1] == (s7::Bytes{2, 3}));
    CHECK(!passive.b_recv(20));
    active.stop();
    passive.stop();
}

static s7_status no_send(void*, const std::uint8_t*, std::size_t) { return S7_OK; }
static s7_status no_receive(void*, std::uint8_t*, std::size_t, std::size_t*, int) { return S7_ERR_TIMEOUT; }

static void test_discovery() {
    s7_dcp_link link{nullptr, {2, 0, 0, 0, 0, 1}, no_send, no_receive};
    CHECK(s7::discover(link, 10).empty());
    CHECK(throws([&] { s7::identify(link, "00:1b:1b:00:00:01", 10); }) == S7_ERR_TIMEOUT);
}

int main() {
    try {
        test_client_server();
        test_partner();
        test_discovery();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "unexpected exception: %s\n", e.what());
        return 1;
    }
    if (failures) return 1;
    std::printf("C++ wrapper tests passed\n");
    return 0;
}
