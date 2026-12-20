# s7-c

[![CI](https://github.com/gijzelaerr/s7-c/actions/workflows/ci.yml/badge.svg)](https://github.com/gijzelaerr/s7-c/actions/workflows/ci.yml)

An unofficial classic S7 library for Siemens PLCs (S7-300/400, and PUT/GET access on S7-1200/1500),
written in C11 with no dependencies. It follows [python-snap7](https://github.com/gijzelaerr/python-snap7)
and aims to cover everything python-snap7 ships: the client, the server emulator, LOGO!, Partner
(BSEND/USEND), S7-200 PPI and PROFINET DCP discovery.

- TPKT/COTP (also routed connections), S7 jobs and replies, USER_DATA and SZL, upload and download,
  PLC control and block information
- Tag addresses (PLC4X and nodeS7), typed values, DB specifications, SZL records, the diagnostic buffer
  and python-snap7's read optimizer
- LOGO! VM addresses, Partner BSEND/USEND frames and reassembly, PPI frames and the PPI exchange,
  DCP Identify frames
- The server emulator's protocol core (memory areas, USER_DATA, PLC control, upload and download, the
  ISO connection), without I/O
- Every codec checked against all 56 kinds of the [s7-lean](https://github.com/gijzelaerr/s7-lean)
  conformance corpus on Linux, macOS and Windows

The TCP client, the server's network loop, the serial PPI transport and a C++17 wrapper are in progress.

> [!WARNING]
> This is an unofficial implementation, not a Siemens product, and it has not been tested against a
> real PLC yet. Use it only with an isolated, non-safety-critical controller.

## Install

```console
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

## Quick start

```c
#include <s7/protocol.h>

/* The S7 job that reads 4 bytes of DB 1 at offset 0, ready to send in a COTP data frame. */
s7_bytes request;
if (s7_encode_db_read(1, 1, 0, 4, &request) == S7_OK) {
    /* ... */
    s7_bytes_free(&request);
}
```

## Documentation

The headers in [`include/s7/`](include/s7) document every function. [CORPUS_PIN](CORPUS_PIN) names
the s7-lean commit whose conformance corpus CI checks, and [CORPUS_KINDS](CORPUS_KINDS) the kinds it
checks; a scheduled workflow opens a pull request when the corpus changes.

## Related projects

This project is one of a family of open-source Siemens S7 libraries and tools:

**Classic S7 (S7-300/400, and PUT/GET on S7-1200/1500)**

- [python-snap7](https://github.com/gijzelaerr/python-snap7): Python client, server emulator and tools (`pip install python-snap7`).
- [s7-lean](https://github.com/gijzelaerr/s7-lean): Lean 4 implementation with machine-checked codec properties; its conformance corpus checks python-snap7.

**S7CommPlus (S7-1200/1500)**

- [s7commplus-python](https://github.com/gijzelaerr/s7commplus-python): Python client and server emulator (`pip install s7commplus`); the behavioural reference for the other implementations.
- [s7commplus-lean](https://github.com/gijzelaerr/s7commplus-lean): Lean 4 implementation with machine-checked codec properties; its conformance corpus checks the other implementations.
- [s7commplus-c](https://github.com/gijzelaerr/s7commplus-c): C11 client with a header-only C++17 wrapper.
- [s7commplus-go](https://github.com/gijzelaerr/s7commplus-go): Go client.
- [s7commplus-rust](https://github.com/gijzelaerr/s7commplus-rust): Rust client.
- [s7commplus-java](https://github.com/gijzelaerr/s7commplus-java): Java client.

**Applications, research and test material**

- [ha-s7](https://github.com/gijzelaerr/ha-s7): Home Assistant integration built on python-snap7 and s7commplus-python.
- [s7-ground-truth](https://github.com/gijzelaerr/s7-ground-truth): TIA Portal test project with expected values, for checking S7 client libraries against real PLCs.
- [s7commplus-research](https://github.com/gijzelaerr/s7commplus-research): Research behind the V1 SessionKey implementation of s7commplus-python.

## License

MIT; see [LICENSE](LICENSE).
