/// @file
/// C++17 wrapper over the C client (s7/client.h) and the LOGO! client: RAII ownership, std::vector buffers and
/// exceptions (s7::Error) instead of status codes.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "s7/client.h"
#include "s7/error.hpp"
#include "s7/logo_client.h"
#include "s7/tags.h"
#include "s7/typed.h"

namespace s7 {

/// Connection parameters; the defaults are python-snap7's.
struct ConnectOptions {
    std::string host;
    std::uint16_t port = 102;
    unsigned rack = 0;
    unsigned slot = 2;  ///< 1 for S7-1200/1500
    unsigned connection_type = S7_CONNECTION_PG;
    std::uint16_t local_tsap = 0x0100;
    std::uint16_t remote_tsap = 0;  ///< 0: derived from the connection type, rack and slot
    std::uint16_t pdu_request = 960;  ///< the PLC grants at most its own
    int timeout_ms = 5000;
    const s7_routing_target* route = nullptr;
    unsigned max_parallel = 8;  ///< read requests on their way at once; the PLC grants at most its own number
};

/// One item of Client::read_multi() and Client::write_multi(): `size` bytes (timers and counters: elements).
struct MultiItem {
    s7_area area = S7_AREA_DB;
    std::uint16_t db_number = 0;
    std::uint32_t start = 0;
    std::uint32_t size = 0;
    Bytes data;  ///< filled by read_multi(); the bytes to write for write_multi()
};

/// The values of one tag, owned (strings included).
class TagValues {
public:
    TagValues() = default;
    TagValues(s7_value* values, std::size_t count) : values_(values), count_(count) {}
    TagValues(TagValues&& other) noexcept { swap(other); }
    TagValues& operator=(TagValues&& other) noexcept {
        swap(other);
        return *this;
    }
    TagValues(const TagValues&) = delete;
    TagValues& operator=(const TagValues&) = delete;
    ~TagValues() { s7_values_free(values_, count_); }

    std::size_t size() const noexcept { return count_; }
    const s7_value& operator[](std::size_t i) const { return values_[i]; }
    const s7_value* begin() const noexcept { return values_; }
    const s7_value* end() const noexcept { return values_ + count_; }

private:
    void swap(TagValues& other) noexcept {
        std::swap(values_, other.values_);
        std::swap(count_, other.count_);
    }
    s7_value* values_ = nullptr;
    std::size_t count_ = 0;
};

/// Parse a PLC4X or nodeS7 tag address (python-snap7's parse_tag with strict=False).
inline s7_tag parse_tag(const std::string& text) {
    s7_tag tag;
    s7_tag_dialect dialect;
    detail::check(s7_parse_tag(text.data(), text.size(), false, &tag, &dialect), "parse_tag");
    return tag;
}

/// A classic S7 client (python-snap7's Client).
class Client {
public:
    Client() : client_(s7_client_new()) {
        if (!client_) throw Error(S7_ERR_NO_MEMORY, "Client");
    }

    void connect(const ConnectOptions& options) {
        s7_connect_options o;
        s7_connect_options_init(&o);
        o.host = options.host.c_str();
        o.port = options.port;
        o.rack = options.rack;
        o.slot = options.slot;
        o.connection_type = options.connection_type;
        o.local_tsap = options.local_tsap;
        o.remote_tsap = options.remote_tsap;
        o.pdu_request = options.pdu_request;
        o.timeout_ms = options.timeout_ms;
        o.max_parallel = options.max_parallel;
        o.route = options.route;
        check(s7_client_connect(get(), &o), "connect");
    }
    void connect(const std::string& host, unsigned rack, unsigned slot, std::uint16_t port = 102) {
        ConnectOptions options;
        options.host = host;
        options.rack = rack;
        options.slot = slot;
        options.port = port;
        connect(options);
    }
    void disconnect() noexcept { s7_client_disconnect(get()); }
    bool connected() const noexcept { return s7_client_connected(get()); }
    std::uint16_t pdu_length() const noexcept { return s7_client_pdu_length(get()); }
    std::uint16_t last_plc_error() const noexcept { return s7_client_last_plc_error(get()); }
    /// Milliseconds the last area read or write, or the last asynchronous job, took (Cli_GetExecTime).
    int exec_time() const noexcept { return s7_client_exec_time(get()); }
    void set_timeout(int timeout_ms) noexcept { s7_client_set_timeout(get(), timeout_ms); }

    // --- memory ---

    /// `count` elements of `word_length` (0: the area's default).
    Bytes read_area(s7_area area, std::uint16_t db_number, std::uint32_t start, std::uint32_t count,
                    s7_word_length word_length = static_cast<s7_word_length>(0)) {
        s7_word_length wl = word_length ? word_length : s7_area_word_length(area);
        Bytes out(static_cast<std::size_t>(count) * s7_word_length_size(wl));
        check(s7_client_read_area(get(), area, db_number, start, wl, count, out.data(), out.size()), "read_area");
        return out;
    }
    void write_area(s7_area area, std::uint16_t db_number, std::uint32_t start, const Bytes& data,
                    s7_word_length word_length = static_cast<s7_word_length>(0)) {
        check(s7_client_write_area(get(), area, db_number, start, word_length, data.data(), data.size()), "write_area");
    }
    Bytes db_read(std::uint16_t db_number, std::uint32_t start, std::size_t size) {
        Bytes out(size);
        check(s7_client_db_read(get(), db_number, start, out.data(), size), "db_read");
        return out;
    }
    void db_write(std::uint16_t db_number, std::uint32_t start, const Bytes& data) {
        check(s7_client_db_write(get(), db_number, start, data.data(), data.size()), "db_write");
    }
    Bytes eb_read(std::uint32_t start, std::size_t size) { return bytes_read(s7_client_eb_read, start, size, "eb_read"); }
    Bytes ab_read(std::uint32_t start, std::size_t size) { return bytes_read(s7_client_ab_read, start, size, "ab_read"); }
    Bytes mb_read(std::uint32_t start, std::size_t size) { return bytes_read(s7_client_mb_read, start, size, "mb_read"); }
    void eb_write(std::uint32_t start, const Bytes& data) { check(s7_client_eb_write(get(), start, data.data(), data.size()), "eb_write"); }
    void ab_write(std::uint32_t start, const Bytes& data) { check(s7_client_ab_write(get(), start, data.data(), data.size()), "ab_write"); }
    void mb_write(std::uint32_t start, const Bytes& data) { check(s7_client_mb_write(get(), start, data.data(), data.size()), "mb_write"); }
    /// Timers and counters: `count` 2-byte elements.
    Bytes tm_read(std::uint32_t start, std::uint32_t count) {
        Bytes out(static_cast<std::size_t>(count) * 2);
        check(s7_client_tm_read(get(), start, count, out.data()), "tm_read");
        return out;
    }
    Bytes ct_read(std::uint32_t start, std::uint32_t count) {
        Bytes out(static_cast<std::size_t>(count) * 2);
        check(s7_client_ct_read(get(), start, count, out.data()), "ct_read");
        return out;
    }
    void tm_write(std::uint32_t start, const Bytes& data) {
        check(s7_client_tm_write(get(), start, static_cast<std::uint32_t>(data.size() / 2), data.data()), "tm_write");
    }
    void ct_write(std::uint32_t start, const Bytes& data) {
        check(s7_client_ct_write(get(), start, static_cast<std::uint32_t>(data.size() / 2), data.data()), "ct_write");
    }
    /// The whole DB (its size from the block info unless `size` is given).
    Bytes db_get(std::uint16_t db_number, std::size_t size = 0) {
        s7_bytes out{};
        check(s7_client_db_get(get(), db_number, size, &out), "db_get");
        return detail::take(out);
    }
    void db_fill(std::uint16_t db_number, std::uint8_t filler, std::size_t size = 0) {
        check(s7_client_db_fill(get(), db_number, filler, size), "db_fill");
    }
    /// Read every item, filling its `data`.
    void read_multi(std::vector<MultiItem>& items) {
        std::vector<s7_multi_item> c(items.size());
        for (std::size_t i = 0; i < items.size(); i++) {
            MultiItem& it = items[i];
            bool elements = it.area == S7_AREA_CT || it.area == S7_AREA_TM;
            it.data.assign(static_cast<std::size_t>(it.size) * (elements ? 2 : 1), 0);
            c[i] = s7_multi_item{it.area, it.db_number, it.start, it.size, it.data.data()};
        }
        check(s7_client_read_multi(get(), c.data(), c.size()), "read_multi");
    }
    void write_multi(const std::vector<MultiItem>& items) {
        std::vector<s7_multi_item> c(items.size());
        for (std::size_t i = 0; i < items.size(); i++) {
            const MultiItem& it = items[i];
            c[i] = s7_multi_item{it.area, it.db_number, it.start, it.size, const_cast<std::uint8_t*>(it.data.data())};
        }
        check(s7_client_write_multi(get(), c.data(), c.size()), "write_multi");
    }

    // --- tags ---

    TagValues read_tag(const s7_tag& tag) {
        s7_value* values = nullptr;
        std::size_t count = 0;
        check(s7_client_read_tag(get(), &tag, &values, &count), "read_tag");
        return TagValues(values, count);
    }
    TagValues read_tag(const std::string& address) { return read_tag(parse_tag(address)); }
    void write_tag(const s7_tag& tag, const std::vector<s7_value>& values) {
        check(s7_client_write_tag(get(), &tag, values.data(), values.size()), "write_tag");
    }
    void write_tag(const std::string& address, const std::vector<s7_value>& values) {
        write_tag(parse_tag(address), values);
    }

    // --- information ---

    Bytes read_szl(std::uint16_t id, std::uint16_t index = 0) {
        s7_bytes out{};
        check(s7_client_read_szl(get(), id, index, &out), "read_szl");
        return detail::take(out);
    }
    std::vector<std::uint16_t> read_szl_list() {
        std::uint16_t* ids = nullptr;
        std::size_t count = 0;
        check(s7_client_read_szl_list(get(), &ids, &count), "read_szl_list");
        std::vector<std::uint16_t> out(ids, ids + count);
        std::free(ids);
        return out;
    }
    s7_cpu_info get_cpu_info() { return read_record<s7_cpu_info>(s7_client_get_cpu_info, "get_cpu_info"); }
    s7_cpu_status get_cpu_state() { return read_record<s7_cpu_status>(s7_client_get_cpu_state, "get_cpu_state"); }
    s7_cp_info get_cp_info() { return read_record<s7_cp_info>(s7_client_get_cp_info, "get_cp_info"); }
    s7_order_code get_order_code() { return read_record<s7_order_code>(s7_client_get_order_code, "get_order_code"); }
    s7_protection get_protection() { return read_record<s7_protection>(s7_client_get_protection, "get_protection"); }
    std::vector<s7_diag_entry> read_diagnostic_buffer() {
        s7_diag_entry* entries = nullptr;
        std::size_t count = 0;
        check(s7_client_read_diagnostic_buffer(get(), &entries, &count), "read_diagnostic_buffer");
        std::vector<s7_diag_entry> out(entries, entries + count);
        std::free(entries);
        return out;
    }
    s7_datetime get_plc_datetime() { return read_record<s7_datetime>(s7_client_get_plc_datetime, "get_plc_datetime"); }
    void set_plc_datetime(const s7_datetime& value) { check(s7_client_set_plc_datetime(get(), &value), "set_plc_datetime"); }
    void set_plc_system_datetime() { check(s7_client_set_plc_system_datetime(get()), "set_plc_system_datetime"); }

    // --- blocks ---

    s7_block_counts list_blocks() { return read_record<s7_block_counts>(s7_client_list_blocks, "list_blocks"); }
    std::vector<s7_block_entry> list_blocks_of_type(s7_block_type type) {
        s7_block_entry* entries = nullptr;
        std::size_t count = 0;
        check(s7_client_list_blocks_of_type(get(), type, &entries, &count), "list_blocks_of_type");
        std::vector<s7_block_entry> out(entries, entries + count);
        std::free(entries);
        return out;
    }
    s7_block_info get_block_info(s7_block_type type, std::uint16_t number) {
        s7_block_info info{};
        check(s7_client_get_block_info(get(), type, number, &info), "get_block_info");
        return info;
    }
    Bytes full_upload(s7_block_type type, std::uint16_t number) {
        s7_bytes out{};
        check(s7_client_full_upload(get(), type, number, &out), "full_upload");
        return detail::take(out);
    }
    Bytes upload(s7_block_type type, std::uint16_t number) {
        s7_bytes out{};
        check(s7_client_upload(get(), type, number, &out), "upload");
        return detail::take(out);
    }
    void download(s7_block_type type, std::uint16_t number, const Bytes& block) {
        check(s7_client_download(get(), type, number, block.data(), block.size()), "download");
    }
    void delete_block(s7_block_type type, std::uint16_t number) { check(s7_client_delete(get(), type, number), "delete"); }

    // --- control ---

    void plc_stop() { check(s7_client_plc_stop(get()), "plc_stop"); }
    void plc_hot_start() { check(s7_client_plc_hot_start(get()), "plc_hot_start"); }
    void plc_cold_start() { check(s7_client_plc_cold_start(get()), "plc_cold_start"); }
    void compress() { check(s7_client_compress(get()), "compress"); }
    void copy_ram_to_rom() { check(s7_client_copy_ram_to_rom(get()), "copy_ram_to_rom"); }
    void set_session_password(const std::string& password) {
        check(s7_client_set_session_password(get(), password.c_str()), "set_session_password");
    }
    void clear_session_password() { check(s7_client_clear_session_password(get()), "clear_session_password"); }
    /// Send a raw S7 PDU and return the PDU that answers it.
    Bytes exchange(const Bytes& pdu) {
        s7_bytes out{};
        check(s7_client_exchange(get(), pdu.data(), pdu.size(), &out), "exchange");
        return detail::take(out);
    }

    // --- LOGO! ---

    /// Connect to a LOGO! with explicit TSAPs (e.g. 0x1000 and 0x2000).
    void logo_connect(const std::string& host, std::uint16_t local_tsap, std::uint16_t logo_tsap,
                      std::uint16_t port = 102, int timeout_ms = 5000) {
        check(s7_logo_connect(get(), host.c_str(), local_tsap, logo_tsap, port, timeout_ms), "logo_connect");
    }
    /// Read a LOGO! VM address ("V10.3", "VW20").
    std::int32_t logo_read(const std::string& address) {
        std::int32_t value = 0;
        check(s7_logo_read(get(), address.c_str(), &value), "logo_read");
        return value;
    }
    void logo_write(const std::string& address, std::int64_t value) {
        check(s7_logo_write(get(), address.c_str(), value), "logo_write");
    }

    // Typed DB access and forcing: python-snap7's db_read_* and db_write_*, force_bit, cancel_force,
    // read_process_image_partitions.

    bool db_read_bool(std::uint16_t db, std::uint32_t byte_offset, unsigned bit) {
        bool v = false;
        check(s7_client_db_read_bool(get(), db, byte_offset, bit, &v), "db_read_bool");
        return v;
    }
    void db_write_bool(std::uint16_t db, std::uint32_t byte_offset, unsigned bit, bool value) {
        check(s7_client_db_write_bool(get(), db, byte_offset, bit, value), "db_write_bool");
    }
    std::uint8_t db_read_byte(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_byte, db, offset, "db_read_byte");
    }
    void db_write_byte(std::uint16_t db, std::uint32_t offset, std::uint8_t v) {
        check(s7_client_db_write_byte(get(), db, offset, v), "db_write_byte");
    }
    std::int16_t db_read_int(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_int, db, offset, "db_read_int");
    }
    void db_write_int(std::uint16_t db, std::uint32_t offset, std::int16_t v) {
        check(s7_client_db_write_int(get(), db, offset, v), "db_write_int");
    }
    std::uint16_t db_read_uint(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_uint, db, offset, "db_read_uint");
    }
    void db_write_uint(std::uint16_t db, std::uint32_t offset, std::uint16_t v) {
        check(s7_client_db_write_uint(get(), db, offset, v), "db_write_uint");
    }
    std::uint16_t db_read_word(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_word, db, offset, "db_read_word");
    }
    void db_write_word(std::uint16_t db, std::uint32_t offset, std::uint16_t v) {
        check(s7_client_db_write_word(get(), db, offset, v), "db_write_word");
    }
    std::int32_t db_read_dint(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_dint, db, offset, "db_read_dint");
    }
    void db_write_dint(std::uint16_t db, std::uint32_t offset, std::int32_t v) {
        check(s7_client_db_write_dint(get(), db, offset, v), "db_write_dint");
    }
    std::uint32_t db_read_udint(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_udint, db, offset, "db_read_udint");
    }
    void db_write_udint(std::uint16_t db, std::uint32_t offset, std::uint32_t v) {
        check(s7_client_db_write_udint(get(), db, offset, v), "db_write_udint");
    }
    std::uint32_t db_read_dword(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_dword, db, offset, "db_read_dword");
    }
    void db_write_dword(std::uint16_t db, std::uint32_t offset, std::uint32_t v) {
        check(s7_client_db_write_dword(get(), db, offset, v), "db_write_dword");
    }
    float db_read_real(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_real, db, offset, "db_read_real");
    }
    void db_write_real(std::uint16_t db, std::uint32_t offset, float v) {
        check(s7_client_db_write_real(get(), db, offset, v), "db_write_real");
    }
    double db_read_lreal(std::uint16_t db, std::uint32_t offset) {
        return typed_read(s7_client_db_read_lreal, db, offset, "db_read_lreal");
    }
    void db_write_lreal(std::uint16_t db, std::uint32_t offset, double v) {
        check(s7_client_db_write_lreal(get(), db, offset, v), "db_write_lreal");
    }
    /// A STRING's characters as Latin-1 bytes.
    std::string db_read_string(std::uint16_t db, std::uint32_t offset) {
        std::uint8_t chars[254];
        std::size_t n = 0;
        check(s7_client_db_read_string(get(), db, offset, chars, sizeof chars, &n), "db_read_string");
        return std::string(reinterpret_cast<const char*>(chars), n);
    }
    /// Write a STRING[max_length] holding Latin-1 bytes, padded with spaces.
    void db_write_string(std::uint16_t db, std::uint32_t offset, const std::string& latin1, std::size_t max_length = 254) {
        check(s7_client_db_write_string(get(), db, offset, reinterpret_cast<const std::uint8_t*>(latin1.data()),
                                        latin1.size(), max_length),
              "db_write_string");
    }
    std::u16string db_read_wstring(std::uint16_t db, std::uint32_t offset) {
        std::vector<std::uint16_t> units(16382);
        std::size_t n = 0;
        check(s7_client_db_read_wstring(get(), db, offset, units.data(), units.size(), &n), "db_read_wstring");
        return std::u16string(units.begin(), units.begin() + static_cast<std::ptrdiff_t>(n));
    }
    void db_write_wstring(std::uint16_t db, std::uint32_t offset, const std::u16string& value,
                          std::size_t max_length = 254) {
        std::vector<std::uint16_t> units(value.begin(), value.end());
        check(s7_client_db_write_wstring(get(), db, offset, units.data(), units.size(), max_length), "db_write_wstring");
    }
    void force_bit(s7_area area, std::uint32_t byte_offset, unsigned bit, bool value) {
        check(s7_client_force_bit(get(), area, byte_offset, bit, value), "force_bit");
    }
    void cancel_force(s7_area area, std::uint32_t byte_offset, unsigned bit) {
        check(s7_client_cancel_force(get(), area, byte_offset, bit), "cancel_force");
    }
    /// Which process image partitions are assigned to which OBs (SZL 0x0025), or only those of `ob` (SZL 0x0225).
    std::vector<s7_process_image_partition> read_process_image_partitions(std::optional<std::uint16_t> ob = {}) {
        s7_process_image_partition* records = nullptr;
        std::size_t count = 0;
        check(ob ? s7_client_read_ob_process_image_partitions(get(), *ob, &records, &count)
                 : s7_client_read_process_image_partitions(get(), &records, &count),
              "read_process_image_partitions");
        std::vector<s7_process_image_partition> out(records, records + count);
        std::free(records);
        return out;
    }

    /// @name Asynchronous jobs (Snap7's Cli_As* functions; see s7/client.h for the rest)
    /// The job runs on a background thread; `out` and `data` must stay alive and unchanged until it completes.
    /// @{
    void as_read_area(s7_area area, std::uint16_t db_number, std::uint32_t start, s7_word_length word_length,
                      std::uint32_t count, Bytes& out) {
        s7_word_length element = word_length ? word_length : s7_area_word_length(area);
        out.resize(static_cast<std::size_t>(count) * s7_word_length_size(element));
        check(s7_client_as_read_area(get(), area, db_number, start, word_length, count, out.data(), out.size()),
              "as_read_area");
    }
    void as_write_area(s7_area area, std::uint16_t db_number, std::uint32_t start, s7_word_length word_length,
                       const Bytes& data) {
        check(s7_client_as_write_area(get(), area, db_number, start, word_length, data.data(), data.size()),
              "as_write_area");
    }
    void as_db_read(std::uint16_t db_number, std::uint32_t start, std::size_t size, Bytes& out) {
        out.resize(size);
        check(s7_client_as_db_read(get(), db_number, start, out.data(), size), "as_db_read");
    }
    void as_db_write(std::uint16_t db_number, std::uint32_t start, const Bytes& data) {
        check(s7_client_as_db_write(get(), db_number, start, data.data(), data.size()), "as_db_write");
    }
    /// False while the job runs; true once it completed (throws its error if it failed).
    bool check_as_completion() {
        s7_status status = s7_client_check_as_completion(get());
        if (status == S7_ERR_BUSY) return false;
        check(status, "check_as_completion");
        return true;
    }
    /// Wait for the job (timeout_ms < 0: without limit); throws its error, or S7_ERR_TIMEOUT.
    void wait_as_completion(int timeout_ms) { check(s7_client_wait_as_completion(get(), timeout_ms), "wait_as_completion"); }
    /// Called on the job's thread when a job completes; an empty function clears it.
    void set_as_callback(std::function<void(s7_client_op, s7_status)> callback) {
        if (!callback) {
            s7_client_set_as_callback(get(), nullptr, nullptr);
            on_done_.reset();
            return;
        }
        auto holder = std::make_unique<std::function<void(s7_client_op, s7_status)>>(std::move(callback));
        s7_client_set_as_callback(get(), &Client::completed, holder.get());
        on_done_ = std::move(holder);
    }
    /// @}

    /// The C handle, for calls the wrapper does not cover.
    s7_client* get() const noexcept { return client_.get(); }

private:
    struct Deleter {
        void operator()(s7_client* c) const noexcept { s7_client_free(c); }
    };

    void check(s7_status status, const char* what) const {
        detail::check(status, what, status == S7_ERR_PLC ? last_plc_error() : 0);
    }
    static void completed(void* context, s7_client_op op, s7_status status) {
        (*static_cast<std::function<void(s7_client_op, s7_status)>*>(context))(op, status);
    }
    Bytes bytes_read(s7_status (*read)(s7_client*, std::uint32_t, std::uint8_t*, std::size_t), std::uint32_t start,
                     std::size_t size, const char* what) {
        Bytes out(size);
        check(read(get(), start, out.data(), size), what);
        return out;
    }
    template <typename T>
    T typed_read(s7_status (*read)(s7_client*, std::uint16_t, std::uint32_t, T*), std::uint16_t db,
                 std::uint32_t offset, const char* what) {
        T value{};
        check(read(get(), db, offset, &value), what);
        return value;
    }
    template <typename T>
    T read_record(s7_status (*read)(s7_client*, T*), const char* what) {
        T value{};
        check(read(get(), &value), what);
        return value;
    }

    // destroyed after client_, whose destructor waits for a running job that may still call it
    std::unique_ptr<std::function<void(s7_client_op, s7_status)>> on_done_;
    std::unique_ptr<s7_client, Deleter> client_;
};

/// Block information from a whole block as Client::full_upload() returns it, without a PLC (Cli_GetPgBlockInfo).
inline s7_block_info pg_block_info(const Bytes& block) {
    s7_block_info info{};
    detail::check(s7_decode_pg_block_info(block.data(), block.size(), &info), "pg_block_info");
    return info;
}

}  // namespace s7
