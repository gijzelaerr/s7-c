#include <s7/s7.hpp>

#include <cstdio>

int main() {
    s7::Server server;
    server.register_area(S7_AREA_DB, 1, s7::Bytes{1, 2, 3});
    std::uint16_t port = server.start("127.0.0.1", 0);
    s7::Client client;
    client.connect("127.0.0.1", 0, 2, port);
    s7::Bytes data = client.db_read(1, 0, 3);
    std::printf("s7 %s read %zu bytes\n", s7_version(), data.size());
    return data == s7::Bytes{1, 2, 3} ? 0 : 1;
}
