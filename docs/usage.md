# Usage

Every C function returns an `s7_status` (`S7_OK` or a negative error, see `s7/status.h` and
`s7_status_string()`). Results the library allocates are `s7_bytes` (release with `s7_bytes_free()`) or
arrays the caller releases with `free()`, as each header says. The C++ wrapper (`s7/s7.hpp`) returns
`std::vector` values and throws `s7::Error` instead.

## Client

```c
#include <s7/client.h>

s7_connect_options options;
s7_connect_options_init(&options); /* port 102, rack 0, slot 2, PDU 960, 8 reads at once, 5 s timeout */
options.host = "192.168.1.10";
options.slot = 1;                  /* S7-1200/1500 (PUT/GET must be allowed) */

s7_client *client = s7_client_new();
if (s7_client_connect(client, &options) != S7_OK) { /* ... */ }

uint8_t data[16];
s7_client_db_read(client, 1, 0, data, sizeof data);       /* DB1.DBB0..15 */
s7_client_mb_write(client, 10, (const uint8_t *)"\x01", 1); /* MB10 */

uint8_t bit;
s7_client_read_area(client, S7_AREA_PE, 0, 0 * 8 + 3, S7_WL_BIT, 1, &bit, 1); /* I0.3 */

uint8_t counters[4];
s7_client_ct_read(client, 5, 2, counters); /* C5 and C6, raw BCD words */

s7_client_free(client);
```

Reads and writes longer than one PDU are split the way python-snap7 splits them. When the PLC refuses a
request the call returns `S7_ERR_PLC` and `s7_client_last_plc_error()` holds its code; an I/O or framing
failure closes the connection.

Typed DB access (`s7/typed.h`) follows python-snap7's `db_read_*`/`db_write_*`: `s7_client_db_read_int()`,
`db_write_real()`, `db_read_string()` (Latin-1 bytes), `db_read_wstring()` (UTF-16 units) and the rest, with
`s7_encode_string()`/`s7_decode_string()` and the WSTRING pair. `s7_client_force_bit()` and
`s7_client_cancel_force()` set and clear one input or output bit by a read-modify-write of the process image
(not the CPU's force function). `s7_client_read_process_image_partitions()` reads SZL 0x0025, which assigns
process image partitions to OBs; it is not a force table, and no S7 CPU reports forced bits through an SZL.

`s7_client_read_multi()` reads many ranges in few requests through python-snap7's read optimizer;
`s7_client_read_tag()`/`s7_client_write_tag()` take PLC4X or nodeS7 addresses parsed with `s7_parse_tag()`
(`"DB1.DBW20:INT"`, `"%MX4.1:BOOL"`, `"DB2,REAL8"`).

CPU information: `s7_client_get_cpu_info()`, `get_cpu_state()`, `get_order_code()`, `get_cp_info()`,
`get_protection()`, `read_szl()`, `read_szl_list()`, `read_diagnostic_buffer()`, the clock
(`get_plc_datetime()`, `set_plc_datetime()`). Blocks: `list_blocks()`, `list_blocks_of_type()`,
`get_block_info()`, `upload()`, `full_upload()`, `download()`, `delete()`. Control: `plc_stop()`,
`plc_hot_start()`, `plc_cold_start()`, `compress()`, `copy_ram_to_rom()`, session passwords.

## LOGO!

```c
#include <s7/logo_client.h>

s7_client *logo = s7_client_new();
s7_logo_connect(logo, "192.168.1.20", 0x1000, 0x2000, 102, 5000); /* TSAPs 10.00 and 20.00 */
int32_t value;
s7_logo_read(logo, "VW20", &value);
s7_logo_write(logo, "V10.3", 1);
```

## Server emulator

```c
#include <s7/protocol.h>
#include <s7/server_io.h>

s7_server *server = s7_server_new();
s7_server_register_area(server, S7_AREA_DB, 1, NULL, 100, false); /* 100 zero bytes */
uint16_t port;
s7_server_start(server, "127.0.0.1", 0, &port); /* 0: a free port */
/* ... clients connect; s7_server_read_area()/write_area() reach the same memory ... */
s7_server_free(server);
```

`s7-server` runs one from the command line with the areas of `integration/emulator.py` and prints
`PORT <n>`. The protocol core (`s7/server.h`) has no I/O and can be driven by your own transport.

## Partner (peer-to-peer)

```c
#include <s7/partner_io.h>

s7_partner_options options;
s7_partner_options_init(&options); /* port 1102, TSAPs 0x0100 -> 0x0102, PDU 480 */
s7_partner *partner = s7_partner_new(true, &options); /* active */
s7_partner_start(partner, NULL, "192.168.1.10");
s7_partner_b_send(partner, 1, block, block_size);
s7_partner_data received;
if (s7_partner_b_recv(partner, 5000, &received) == S7_OK) {
    /* received.count == 0: a BSEND block in items[0]; 1-4: a USEND frame */
    s7_partner_data_free(&received);
}
s7_partner_free(partner);
```

A passive partner (`s7_partner_new(false, ...)`) listens and accepts its peer on a background thread;
`s7_partner_wait_connected()` waits for it. `as_b_send`/`as_b_recv` run on threads with check, wait and
callbacks.

## S7-200 over PPI

```c
#include <s7/ppi_client.h>

s7_serial *serial;
s7_serial_open("/dev/ttyUSB0", 9600, 150, &serial); /* "COM3" on Windows */
s7_ppi_port port = s7_serial_port(serial);
s7_ppi_client *ppi = s7_ppi_client_new(&port, 2, 0, 3); /* station 2, master 0, 3 retries */
s7_ppi_client_connect(ppi);
uint8_t v[4];
s7_ppi_client_v_read(ppi, 100, v, 4); /* VB100..103 */
s7_ppi_client_free(ppi);
s7_serial_close(serial);
```

Any transport works: fill an `s7_ppi_port` with your own read and write callbacks.

## Discovery

```c
#include <s7/discovery_io.h>

s7_dcp_socket *socket;
if (s7_dcp_open("192.168.1.5", &socket) == S7_OK) { /* the local interface's address; Linux, CAP_NET_RAW */
    s7_dcp_link link = s7_dcp_socket_link(socket);
    s7_dcp_result *devices;
    size_t count;
    s7_dcp_discover(&link, 5000, &devices, &count);
    /* devices[i].name, .ip, .mac ... */
    free(devices);
    s7_dcp_close(socket);
}
```

On other systems, fill an `s7_dcp_link` with send and receive callbacks over libpcap, Npcap or BPF.

## Codecs without I/O

`s7/protocol.h`, `s7/iso.h`, `s7/szl.h`, `s7/tags.h`, `s7/values.h`, `s7/db.h`, `s7/optimizer.h`,
`s7/logo.h`, `s7/partner.h`, `s7/ppi.h`, `s7/discovery.h` and `s7/server.h` encode and decode the
protocol without touching a socket, for your own transport or for analysis tools.

## C++

```cpp
#include <s7/s7.hpp>

s7::Server server;
server.register_area(S7_AREA_DB, 1, 100);
std::uint16_t port = server.start("127.0.0.1", 0);

s7::Client client;
client.connect("127.0.0.1", 0, 2, port);
client.db_write(1, 0, {1, 2, 3});
s7::Bytes data = client.db_read(1, 0, 3);
try {
    client.db_read(9, 0, 1);
} catch (const s7::Error& e) {
    /* e.status() == S7_ERR_PLC, e.plc_error() holds the PLC's code */
}
```

With CMake, link `s7::s7` (C) or `s7::cpp` (C++) after `find_package(s7)`; without it, use
`pkg-config --cflags --libs s7`.
