# s7-c

[![CI](https://github.com/gijzelaerr/s7-c/actions/workflows/ci.yml/badge.svg)](https://github.com/gijzelaerr/s7-c/actions/workflows/ci.yml)

An unofficial classic S7 library for Siemens PLCs (S7-300/400, and PUT/GET access on S7-1200/1500),
written in C11 with no dependencies. It follows [python-snap7](https://github.com/gijzelaerr/python-snap7)
and aims to cover everything python-snap7 ships: the client, the server emulator, LOGO!, Partner
(BSEND/USEND), S7-200 PPI and PROFINET DCP discovery.

- A blocking TCP client with python-snap7's operations: area, DB, counter and timer reads and writes
  split to the negotiated PDU, multi-item reads through the read optimizer, tags, SZL and CPU
  information, the diagnostic buffer, the PLC clock, session passwords, block lists and information,
  upload, download, delete and PLC control; Snap7's asynchronous jobs (`s7_client_as_*`) and execution time,
  and block information read from a block in memory (`s7_decode_pg_block_info`)
- The server emulator on TCP (`s7/server_io.h`, one thread per client) and `s7-server`, which serves
  the areas of `integration/emulator.py`; with Snap7's server events, event and log masks, area locks and
  read/write callback
- Partner connections (`s7/partner_io.h`): active or passive, BSEND blocks and USEND frames,
  synchronous and asynchronous, interoperating with python-snap7's Partner
- A LOGO! client (`s7/logo_client.h`) for VM addresses such as `V10.3` and `VW20`
- An S7-200 PPI client (`s7/ppi_client.h`) over a serial port (8E1, POSIX and Windows) or any port
  callbacks
- A header-only C++17 wrapper (`s7/s7.hpp`): `s7::Client`, `s7::Server`, `s7::Partner`, `s7::PpiClient`,
  discovery, with RAII and exceptions
- PROFINET DCP discovery (`s7/discovery_io.h`): Identify-All and Identify over a Linux raw socket or
  your own Ethernet link callbacks
- `s7-cli`, the command-line tool of s7-lean's [CLI contract](https://github.com/gijzelaerr/s7-lean/blob/main/docs/CLI.md)
- TPKT/COTP (also routed connections), S7 jobs and replies, USER_DATA and SZL, upload and download,
  PLC control and block information
- Tag addresses (PLC4X and nodeS7), typed values, DB specifications, SZL records, the diagnostic buffer
  and python-snap7's read optimizer
- LOGO! VM addresses, Partner BSEND/USEND frames and reassembly, PPI frames and the PPI exchange,
  DCP Identify frames
- The server emulator's protocol core (memory areas, USER_DATA, PLC control, upload and download, the
  ISO connection), also usable without I/O
- Every codec checked against all 56 kinds of the [s7-lean](https://github.com/gijzelaerr/s7-lean)
  conformance corpus on Linux, macOS and Windows

CI also runs the client and `s7-cli` against python-snap7's server emulator, runs the same client
tests and python-snap7's client against `s7-server`, and compares the request bytes with
python-snap7's, and runs python-snap7's Partner against the C partner both ways. It also runs s7-c's client,
server and partner against native [Snap7](https://snap7.sourceforge.net/)'s; [docs/snap7.md](docs/snap7.md) compares the two.

> [!WARNING]
> This is an unofficial implementation, not a Siemens product. It has been tested against the python-snap7
> emulator and, for reads only, against real S7-1200 and S7-1500 CPUs with PUT/GET enabled. Use it only with
> an isolated, non-safety-critical controller.

## Install

```console
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
cmake --install build --prefix /usr/local
```

This installs the library, the headers, `s7-cli`, `s7-server`, a CMake package and a pkg-config file.
Use it with `find_package(s7)` and `target_link_libraries(app PRIVATE s7::s7)` (or `s7::cpp` for the C++
wrapper), or with `pkg-config --cflags --libs s7`. A project can also add this repository with
`add_subdirectory()` or `FetchContent`.

## Quick start

```c
#include <s7/client.h>

s7_connect_options options;
s7_connect_options_init(&options);
options.host = "192.168.1.10";
options.slot = 2; /* 1 for S7-1200/1500 */

s7_client *client = s7_client_new();
uint8_t data[4];
if (s7_client_connect(client, &options) == S7_OK && s7_client_db_read(client, 1, 0, data, sizeof data) == S7_OK) {
    /* ... */
}
s7_client_free(client);
```

The header-only C++17 wrapper (`#include <s7/s7.hpp>`) owns its handles, returns `std::vector` buffers and
throws `s7::Error`:

```cpp
#include <s7/s7.hpp>

s7::Client client;
client.connect("192.168.1.10", 0, 2);
s7::Bytes data = client.db_read(1, 0, 4);
client.db_write(1, 0, {1, 2, 3, 4});
```

```console
s7-cli --host 192.168.1.10 read db 1 0 4
s7-cli --host 192.168.1.10 --allow-write write db 1 0 01020304
```

## Documentation

- [docs/usage.md](docs/usage.md): the client, LOGO!, the server emulator, Partner, PPI, discovery and C++
- [docs/cli.md](docs/cli.md): `s7-cli`
- [docs/development.md](docs/development.md): building, testing and the conformance corpus
- [CHANGELOG.md](CHANGELOG.md)

The headers in [`include/s7/`](include/s7) document every function; `doxygen` builds the API reference
into `build-docs/html`. [CORPUS_PIN](CORPUS_PIN) names
the s7-lean commit whose conformance corpus CI checks, and [CORPUS_KINDS](CORPUS_KINDS) the kinds it
checks; a scheduled workflow opens a pull request when the corpus changes. [SNAP7_PIN](SNAP7_PIN) names
the python-snap7 commit whose emulator and request bytes CI checks against (`integration/`).

## Feedback

Tried it on a real PLC? [Tell us how it went](https://github.com/gijzelaerr/s7-c/issues/new?template=plc-report.yml),
also when everything worked: it shows which CPUs and firmware versions the library works with. For anything that
fails, open a [bug report](https://github.com/gijzelaerr/s7-c/issues/new?template=bug.yml).

## Related projects

This project is one of a family of open-source Siemens S7 libraries and tools:

**Classic S7 (S7-300/400, and PUT/GET on S7-1200/1500)**

- [python-snap7](https://github.com/gijzelaerr/python-snap7): Python client, server emulator and tools (`pip install python-snap7`).
- [s7-lean](https://github.com/gijzelaerr/s7-lean): Lean 4 implementation with machine-checked codec properties; its conformance corpus checks the other implementations.
- [s7-go](https://github.com/gijzelaerr/s7-go): Go client, server and tools.
- [s7-rust](https://github.com/gijzelaerr/s7-rust): Rust client, server and tools.
- [s7-java](https://github.com/gijzelaerr/s7-java): Java client, server and tools.
- [s7-dotnet](https://github.com/gijzelaerr/s7-dotnet): C# client, server and tools for .NET.
- [s7-node](https://github.com/gijzelaerr/s7-node): TypeScript client, server and tools for Node.js.

**S7CommPlus (S7-1200/1500)**

- [s7commplus-python](https://github.com/gijzelaerr/s7commplus-python): Python client and server emulator (`pip install s7commplus`); the behavioural reference for the other implementations.
- [s7commplus-lean](https://github.com/gijzelaerr/s7commplus-lean): Lean 4 implementation with machine-checked codec properties; its conformance corpus checks the other implementations.
- [s7commplus-c](https://github.com/gijzelaerr/s7commplus-c): C11 client with a header-only C++17 wrapper.
- [s7commplus-go](https://github.com/gijzelaerr/s7commplus-go): Go client.
- [s7commplus-rust](https://github.com/gijzelaerr/s7commplus-rust): Rust client.
- [s7commplus-java](https://github.com/gijzelaerr/s7commplus-java): Java client.
- [s7commplus-dotnet](https://github.com/gijzelaerr/s7commplus-dotnet): C# client for .NET.
- [s7commplus-node](https://github.com/gijzelaerr/s7commplus-node): TypeScript client for Node.js.

**Applications, research and test material**

- [ha-s7](https://github.com/gijzelaerr/ha-s7): Home Assistant integration built on python-snap7 and s7commplus-python.
- [s7-ground-truth](https://github.com/gijzelaerr/s7-ground-truth): TIA Portal test project with expected values, for checking S7 client libraries against real PLCs.
- [s7commplus-research](https://github.com/gijzelaerr/s7commplus-research): Research behind the V1 SessionKey implementation of s7commplus-python.

## License

MIT; see [LICENSE](LICENSE).
