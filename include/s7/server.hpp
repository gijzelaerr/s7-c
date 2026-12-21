/// @file
/// C++17 wrapper over the TCP server emulator (s7/server_io.h).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "s7/error.hpp"
#include "s7/server_io.h"

namespace s7 {

/// python-snap7's Server: register areas, start, and read or change them while clients use them.
class Server {
public:
    Server() : server_(s7_server_new()) {
        if (!server_) throw Error(S7_ERR_NO_MEMORY, "Server");
    }

    /// Register (or replace) an area with these bytes; `code` is the wire area (S7_AREA_DB, S7_AREA_MK, ...).
    void register_area(std::uint8_t code, std::uint32_t index, const Bytes& data, bool read_only = false) {
        detail::check(s7_server_register_area(get(), code, index, data.data(), data.size(), read_only), "register_area");
    }
    /// Register an area of `size` zero bytes.
    void register_area(std::uint8_t code, std::uint32_t index, std::size_t size, bool read_only = false) {
        detail::check(s7_server_register_area(get(), code, index, nullptr, size, read_only), "register_area");
    }
    void unregister_area(std::uint8_t code, std::uint32_t index) {
        detail::check(s7_server_unregister_area(get(), code, index), "unregister_area");
    }
    Bytes read_area(std::uint8_t code, std::uint32_t index, std::size_t offset, std::size_t size) {
        Bytes out(size);
        detail::check(s7_server_read_area(get(), code, index, offset, out.data(), size), "read_area");
        return out;
    }
    void write_area(std::uint8_t code, std::uint32_t index, std::size_t offset, const Bytes& data) {
        detail::check(s7_server_write_area(get(), code, index, offset, data.data(), data.size()), "write_area");
    }
    std::uint8_t cpu_state() { return s7_server_cpu_state(get()); }
    void set_cpu_state(std::uint8_t state) { s7_server_set_cpu_state(get(), state); }

    /// Start serving; returns the port it listens on (useful with port 0).
    std::uint16_t start(const std::string& address = "0.0.0.0", std::uint16_t port = 102) {
        std::uint16_t bound = 0;
        detail::check(s7_server_start(get(), address.c_str(), port, &bound), "start");
        return bound;
    }
    void stop() noexcept { s7_server_stop(get()); }
    bool running() { return s7_server_running(get()); }
    std::size_t client_count() { return s7_server_client_count(get()); }

    s7_server* get() const noexcept { return server_.get(); }

private:
    struct Deleter {
        void operator()(s7_server* s) const noexcept { s7_server_free(s); }
    };
    std::unique_ptr<s7_server, Deleter> server_;
};

}  // namespace s7
