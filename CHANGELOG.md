# Changelog

## Unreleased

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
