/// @file
/// C++17 wrapper: the exception every wrapper call throws, and owned byte buffers.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "s7/status.h"

namespace s7 {

using Bytes = std::vector<std::uint8_t>;

/// A failed call: the C status and, for a PLC refusal, the PLC's error code.
class Error : public std::runtime_error {
public:
    Error(s7_status status, const std::string& what, std::uint16_t plc_error = 0)
        : std::runtime_error(what + ": " + s7_status_string(status)), status_(status), plc_error_(plc_error) {}
    s7_status status() const noexcept { return status_; }
    std::uint16_t plc_error() const noexcept { return plc_error_; }

private:
    s7_status status_;
    std::uint16_t plc_error_;
};

namespace detail {
inline void check(s7_status status, const char* what, std::uint16_t plc_error = 0) {
    if (status != S7_OK) throw Error(status, what, plc_error);
}

/// Copy a C result into a vector and release it.
inline Bytes take(s7_bytes& bytes) {
    Bytes out(bytes.data, bytes.data + bytes.size);
    s7_bytes_free(&bytes);
    return out;
}
}  // namespace detail

}  // namespace s7
