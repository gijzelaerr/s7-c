/// @file
/// C++17 wrapper over the S7-200 PPI client and its serial port (s7/ppi_client.h).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "s7/error.hpp"
#include "s7/ppi_client.h"

namespace s7 {

/// A serial port opened with PPI's 8E1 settings.
class SerialPort {
public:
    explicit SerialPort(const std::string& path, std::uint32_t baudrate = 9600, int timeout_ms = 150) {
        s7_serial* s = nullptr;
        detail::check(s7_serial_open(path.c_str(), baudrate, timeout_ms, &s), "SerialPort");
        serial_.reset(s);
    }
    s7_ppi_port port() const noexcept { return s7_serial_port(serial_.get()); }

private:
    struct Deleter {
        void operator()(s7_serial* s) const noexcept { s7_serial_close(s); }
    };
    std::unique_ptr<s7_serial, Deleter> serial_;
};

/// python-snap7's PPIClient over any port (a SerialPort's or your own callbacks). The port must outlive it.
class PpiClient {
public:
    explicit PpiClient(const s7_ppi_port& port, std::uint8_t station = 2, std::uint8_t local_station = 0,
                       unsigned retries = 3)
        : client_(s7_ppi_client_new(&port, station, local_station, retries)) {
        if (!client_) throw Error(S7_ERR_ARGUMENT, "PpiClient");
    }
    void connect() { detail::check(s7_ppi_client_connect(client_.get()), "connect"); }
    std::uint16_t pdu_length() const noexcept { return s7_ppi_client_pdu_length(client_.get()); }
    /// `count` items: bytes, or 16-bit words for AI, AQ, C and T.
    Bytes read_area(s7_ppi_area area, std::uint32_t start, std::uint32_t count) {
        Bytes out(static_cast<std::size_t>(count) * s7_ppi_item_size(area));
        detail::check(s7_ppi_client_read_area(client_.get(), area, start, count, out.data()), "read_area");
        return out;
    }
    void write_area(s7_ppi_area area, std::uint32_t start, const Bytes& data) {
        detail::check(s7_ppi_client_write_area(client_.get(), area, start, data.data(), data.size()), "write_area");
    }
    Bytes v_read(std::uint32_t start, std::size_t size) {
        Bytes out(size);
        detail::check(s7_ppi_client_v_read(client_.get(), start, out.data(), size), "v_read");
        return out;
    }
    void v_write(std::uint32_t start, const Bytes& data) {
        detail::check(s7_ppi_client_v_write(client_.get(), start, data.data(), data.size()), "v_write");
    }

private:
    struct Deleter {
        void operator()(s7_ppi_client* c) const noexcept { s7_ppi_client_free(c); }
    };
    std::unique_ptr<s7_ppi_client, Deleter> client_;
};

}  // namespace s7
