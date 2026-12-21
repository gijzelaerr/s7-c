# Changelog

## Unreleased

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
