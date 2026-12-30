# Changelog

## 0.2.1 (2026-12-30)

- `s7_client_db_read_string()` (`s7::Client::db_read_string()`) checks the string against the bytes it asked for. It
  reads the string's header first and then the whole string; when the second reply declared a longer string than the
  first, it returned up to 253 bytes of the program's own uninitialized memory as text. It is now `S7_ERR_TRUNCATED`.
- `s7_render_plc4x` keeps the number of elements of a BOOL array. `DB1.DBX9.4:BOOL[6]` was written as
  `DB1.DBX9.4:BOOL`, which reads back as a single bit.

## 0.2.0 (2026-12-25)

- Reading is up to 3 times as fast on an S7-1200 or S7-1500, for reads that take several requests. The client sends up
  to 8 read requests before it waits for the first reply; the new `max_parallel` in `s7_connect_options` changes that,
  and the PLC grants at most its own number (an S7-1215C and an S7-1512SP: 3). It asks for a PDU length of 960 instead
  of 480, which halves the requests of a long read or write on an S7-1500. Writes still go one at a time.
- `s7_client_read_tag()` and `s7_client_write_tag()` refuse a DB number above 65535 with `S7_ERR_RANGE`; before, it
  was cut off, so a tag of DB 65537 read or wrote DB 1.
- A block list, SZL or other answer in several fragments whose next fragment the PLC refuses is `S7_ERR_PLC` instead
  of a shortened answer.
- Server: `s7_server_stop()` and `s7_server_free()` no longer hang while a client waits for a locked area, the waiting
  write is dropped, and a server that cannot accept clients for a while no longer uses a whole CPU core.
- `s7_partner_u_send()` refuses data that does not fit when the peer negotiated a very small PDU.
- The client's timeout bounds a whole reply. Before, every byte or fragment that arrived restarted it, so a PLC that
  trickled its reply could hold a call for minutes.
- `s7_client_*` calls skip up to three replies to earlier requests, and close the connection when a reply does not match
  its request. Before, one repeated reply left every later call one reply behind.
- Breaking: `s7_client_read_force_table()`, `s7_parse_force_table()`, `s7_force_entry` and
  `s7::Client::read_force_table()` are gone. SZL 0x0025 is not a force table: Siemens defines it as the assignment
  of process image partitions to OBs, with 4-byte records, and no S7 CPU reports forced bits through an SZL.
  `s7_client_read_process_image_partitions()` (SZL 0x0025), `s7_client_read_ob_process_image_partitions()`
  (SZL 0x0225), `s7_parse_process_image_partitions()` and `s7::Client::read_process_image_partitions(ob)` read
  it as python-snap7's `read_process_image_partitions` does, and return the CPU's refusal (S7_ERR_PLC on
  S7-1200 and S7-1500 CPUs).
- What Snap7 had and s7-c did not: asynchronous client jobs (`s7_client_as_*`, `s7_client_check_as_completion`,
  `s7_client_wait_as_completion`, `s7_client_set_as_callback`), `s7_client_exec_time`, offline block information
  (`s7_decode_pg_block_info`, compared with Snap7's `Cli_GetPgBlockInfo` in `integration/snap7_compat.py`), and
  the server's events (queue, events and read events callbacks, event and log masks, event texts), area locks,
  read/write callback and client limit (`s7_server_set_max_clients`). The C++ wrapper has them too.
- The server emulator answers a native Snap7 client like a CPU, as python-snap7's does since
  gijzelaerr/python-snap7#1057: SZL 0x0000 has its partial-list header and lists the diagnostic buffer, SZL
  0x00A0 answers one record, an uploaded DB is a whole block (header, MC7 code, 56-byte footer), and a
  downloaded block larger than its DB stores its MC7 code, so an uploaded block downloads back.
- `s7_client_upload()` returns the MC7 code the block header declares, not the footer after it.
- CI checks the client, server and partner against native Snap7 (`integration/snap7_compat.py`), and
  [docs/snap7.md](docs/snap7.md) compares the two libraries.

## 0.1.0 (2026-12-21)

First release: everything python-snap7 ships, in C11 with a header-only C++17 wrapper.

- Typed DB access (`s7/typed.h`, and `s7::Client`): python-snap7's `db_read_*`/`db_write_*`, the STRING and
  WSTRING codecs, `s7_client_force_bit()`, `s7_client_cancel_force()` and `s7_client_read_force_table()`.
- Codecs for TPKT/COTP, S7 jobs and replies, USER_DATA, SZL, upload/download, PLC control, tags, values,
  DB specifications, the read optimizer, LOGO!, Partner, PPI and DCP; all 56 kinds of the s7-lean
  conformance corpus pass.
- Client over TCP, LOGO! client, server emulator (TCP), Partner (active/passive, async), PPI over a serial
  port, DCP discovery.
- `s7-cli` (s7-lean's CLI contract) and `s7-server`.
- C++17 wrapper, CMake package (`find_package(s7)`) and pkg-config file.
