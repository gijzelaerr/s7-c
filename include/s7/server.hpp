/// @file
/// C++17 wrapper over the TCP server emulator (s7/server_io.h).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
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

    /// @name Events, masks, area locks and the read/write callback (see s7/server_io.h)
    /// Callbacks run on server threads; an empty function clears one.
    /// @{
    using EventCallback = std::function<void(const s7_server_event&)>;
    using RwCallback = std::function<bool(std::uint32_t sender, const s7_server_access&, std::uint8_t* data)>;

    void set_events_callback(EventCallback callback) {
        set_event_callback(on_event_, std::move(callback), s7_server_set_events_callback);
    }
    void set_read_events_callback(EventCallback callback) {
        set_event_callback(on_read_, std::move(callback), s7_server_set_read_events_callback);
    }
    void set_rw_area_callback(RwCallback callback) {
        if (!callback) {
            s7_server_set_rw_area_callback(get(), nullptr, nullptr);
            on_rw_.reset();
            return;
        }
        auto holder = std::make_unique<RwCallback>(std::move(callback));
        s7_server_set_rw_area_callback(get(), &Server::rw, holder.get());
        on_rw_ = std::move(holder);
    }
    std::optional<s7_server_event> pick_event() {
        s7_server_event event{};
        if (!s7_server_pick_event(get(), &event)) return std::nullopt;
        return event;
    }
    void clear_events() { s7_server_clear_events(get()); }
    std::uint32_t get_mask(int kind) { return s7_server_get_mask(get(), kind); }
    void set_mask(int kind, std::uint32_t mask) { detail::check(s7_server_set_mask(get(), kind, mask), "set_mask"); }
    static std::string event_text(const s7_server_event& event) {
        std::string text(s7_server_event_text(&event, nullptr, 0), '\0');
        s7_server_event_text(&event, text.data(), text.size() + 1);
        return text;
    }
    void lock_area(std::uint8_t code, std::uint32_t index) {
        detail::check(s7_server_lock_area(get(), code, index), "lock_area");
    }
    void unlock_area(std::uint8_t code, std::uint32_t index) {
        detail::check(s7_server_unlock_area(get(), code, index), "unlock_area");
    }
    void set_max_clients(std::size_t max_clients) {
        detail::check(s7_server_set_max_clients(get(), max_clients), "set_max_clients");
    }
    /// @}

    s7_server* get() const noexcept { return server_.get(); }

private:
    static void event(void* context, const s7_server_event* e) { (*static_cast<EventCallback*>(context))(*e); }
    static bool rw(void* context, std::uint32_t sender, const s7_server_access* access, std::uint8_t* data) {
        return (*static_cast<RwCallback*>(context))(sender, *access, data);
    }
    void set_event_callback(std::unique_ptr<EventCallback>& slot, EventCallback callback,
                            void (*set)(s7_server*, s7_server_event_callback, void*)) {
        if (!callback) {
            set(get(), nullptr, nullptr);
            slot.reset();
            return;
        }
        auto holder = std::make_unique<EventCallback>(std::move(callback));
        set(get(), &Server::event, holder.get());
        slot = std::move(holder);
    }

    struct Deleter {
        void operator()(s7_server* s) const noexcept { s7_server_free(s); }
    };
    // destroyed after server_, whose threads may still call them while it stops
    std::unique_ptr<EventCallback> on_event_, on_read_;
    std::unique_ptr<RwCallback> on_rw_;
    std::unique_ptr<s7_server, Deleter> server_;
};

}  // namespace s7
