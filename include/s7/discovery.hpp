/// @file
/// C++17 wrapper over PROFINET DCP discovery (s7/discovery_io.h).
#pragma once

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "s7/discovery_io.h"
#include "s7/error.hpp"

namespace s7 {

/// Identify-All over a link; the devices that answered within timeout_ms.
inline std::vector<s7_dcp_result> discover(const s7_dcp_link& link, int timeout_ms = 5000) {
    s7_dcp_result* devices = nullptr;
    std::size_t count = 0;
    detail::check(s7_dcp_discover(&link, timeout_ms, &devices, &count), "discover");
    std::vector<s7_dcp_result> out(devices, devices + count);
    std::free(devices);
    return out;
}

/// Identify one device by MAC ("00:1b:1b:12:34:56"); throws s7::Error with S7_ERR_TIMEOUT when it stays silent.
inline s7_dcp_result identify(const s7_dcp_link& link, const std::string& mac, int timeout_ms = 5000) {
    s7_dcp_result device{};
    detail::check(s7_dcp_identify(&link, mac.c_str(), timeout_ms, &device), "identify");
    return device;
}

/// A raw Ethernet socket on the interface with this IPv4 address (Linux, needs CAP_NET_RAW).
class DcpSocket {
public:
    explicit DcpSocket(const std::string& ip) {
        s7_dcp_socket* s = nullptr;
        detail::check(s7_dcp_open(ip.c_str(), &s), "DcpSocket");
        socket_.reset(s);
    }
    s7_dcp_link link() const noexcept { return s7_dcp_socket_link(socket_.get()); }

private:
    struct Deleter {
        void operator()(s7_dcp_socket* s) const noexcept { s7_dcp_close(s); }
    };
    std::unique_ptr<s7_dcp_socket, Deleter> socket_;
};

}  // namespace s7
