/// @file
/// C++17 wrapper over partner connections (s7/partner_io.h).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "s7/error.hpp"
#include "s7/partner_io.h"

namespace s7 {

/// What one receive got: a BSEND block (`usend` false, one item) or a USEND frame (one to four items).
struct PartnerData {
    bool usend = false;
    std::uint32_t r_id = 0;
    std::vector<Bytes> items;

    static PartnerData from(const s7_partner_data& d) {
        PartnerData out;
        out.usend = d.count > 0;
        out.r_id = d.r_id;
        std::size_t n = d.count ? d.count : 1;
        for (std::size_t i = 0; i < n; i++) out.items.emplace_back(d.items[i].data, d.items[i].data + d.items[i].size);
        return out;
    }
};

/// python-snap7's Partner.
class Partner {
public:
    explicit Partner(bool active, const s7_partner_options* options = nullptr)
        : partner_(s7_partner_new(active, options)) {
        if (!partner_) throw Error(S7_ERR_NO_MEMORY, "Partner");
    }
    static s7_partner_options default_options() {
        s7_partner_options o;
        s7_partner_options_init(&o);
        return o;
    }

    void start(const std::string& local_ip, const std::string& remote_ip = "") {
        detail::check(s7_partner_start(get(), local_ip.empty() ? nullptr : local_ip.c_str(),
                                       remote_ip.empty() ? nullptr : remote_ip.c_str()),
                      "start");
    }
    /// True once connected; false when timeout_ms passed first.
    bool wait_connected(int timeout_ms) {
        s7_status st = s7_partner_wait_connected(get(), timeout_ms);
        if (st == S7_ERR_TIMEOUT) return false;
        detail::check(st, "wait_connected");
        return true;
    }
    void stop() noexcept { s7_partner_stop(get()); }
    s7_partner_status status() { return s7_partner_get_status(get()); }
    std::uint16_t pdu_length() { return s7_partner_pdu_length(get()); }
    std::uint16_t listen_port() { return s7_partner_listen_port(get()); }
    s7_partner_stats stats() {
        s7_partner_stats s{};
        s7_partner_get_stats(get(), &s);
        return s;
    }

    void b_send(std::uint32_t r_id, const Bytes& data) {
        detail::check(s7_partner_b_send(get(), r_id, data.data(), data.size()), "b_send");
    }
    void u_send(std::uint32_t r_id, const std::vector<Bytes>& items) {
        std::vector<const std::uint8_t*> pointers;
        std::vector<std::size_t> sizes;
        for (const Bytes& item : items) {
            pointers.push_back(item.data());
            sizes.push_back(item.size());
        }
        detail::check(s7_partner_u_send(get(), r_id, pointers.data(), sizes.data(), items.size()), "u_send");
    }
    /// One block or USEND frame, or nothing when timeout_ms passed.
    std::optional<PartnerData> b_recv(int timeout_ms) {
        s7_partner_data d{};
        s7_status st = s7_partner_b_recv(get(), timeout_ms, &d);
        if (st == S7_ERR_TIMEOUT) return std::nullopt;
        detail::check(st, "b_recv");
        PartnerData out = PartnerData::from(d);
        s7_partner_data_free(&d);
        return out;
    }

    void as_b_send(std::uint32_t r_id, const Bytes& data) {
        detail::check(s7_partner_as_b_send(get(), r_id, data.data(), data.size()), "as_b_send");
    }
    /// True when the asynchronous send finished (it throws if it failed), false while it runs.
    bool check_as_b_send() { return finished(s7_partner_check_as_b_send(get()), "as_b_send"); }
    bool wait_as_b_send(int timeout_ms) { return finished(s7_partner_wait_as_b_send(get(), timeout_ms), "as_b_send"); }
    void as_b_recv() { detail::check(s7_partner_as_b_recv(get()), "as_b_recv"); }
    std::optional<PartnerData> check_as_b_recv() {
        s7_partner_data d{};
        return received(s7_partner_check_as_b_recv(get(), &d), d);
    }
    std::optional<PartnerData> wait_as_b_recv(int timeout_ms) {
        s7_partner_data d{};
        return received(s7_partner_wait_as_b_recv(get(), timeout_ms, &d), d);
    }

    /// Called on the asynchronous receive thread for every block or frame it receives.
    void on_receive(std::function<void(const PartnerData&)> callback) {
        on_receive_ = std::move(callback);
        s7_partner_set_recv_callback(get(), on_receive_ ? &Partner::receive_trampoline : nullptr, this);
    }
    /// Called on the asynchronous send thread with each send's result.
    void on_send(std::function<void(s7_status)> callback) {
        on_send_ = std::move(callback);
        s7_partner_set_send_callback(get(), on_send_ ? &Partner::send_trampoline : nullptr, this);
    }

    s7_partner* get() const noexcept { return partner_.get(); }

private:
    struct Deleter {
        void operator()(s7_partner* p) const noexcept { s7_partner_free(p); }
    };
    static bool finished(s7_status st, const char* what) {
        if (st == S7_ERR_BUSY || st == S7_ERR_TIMEOUT) return false;
        detail::check(st, what);
        return true;
    }
    static std::optional<PartnerData> received(s7_status st, s7_partner_data& d) {
        if (st == S7_ERR_BUSY || st == S7_ERR_TIMEOUT) return std::nullopt;
        detail::check(st, "as_b_recv");
        PartnerData out = PartnerData::from(d);
        s7_partner_data_free(&d);
        return out;
    }
    static void receive_trampoline(void* context, const s7_partner_data* data) {
        auto* self = static_cast<Partner*>(context);
        if (self->on_receive_) self->on_receive_(PartnerData::from(*data));
    }
    static void send_trampoline(void* context, s7_status result) {
        auto* self = static_cast<Partner*>(context);
        if (self->on_send_) self->on_send_(result);
    }

    std::function<void(const PartnerData&)> on_receive_;
    std::function<void(s7_status)> on_send_;
    std::unique_ptr<s7_partner, Deleter> partner_;  // destroyed first: stops the threads that call back
};

}  // namespace s7
