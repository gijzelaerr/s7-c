# Development

```console
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

`S7_CXX=OFF` skips the C++ wrapper's test. The CI build on Linux and macOS adds
`-fsanitize=address,undefined -fno-sanitize-recover=all`; a ThreadSanitizer build
(`-DCMAKE_C_FLAGS=-fsanitize=thread -DCMAKE_CXX_FLAGS=-fsanitize=thread`) checks the server and partner threads.

## Conformance corpus

`s7-decode-oracle` answers the line protocol of s7-lean's `DecodeMain.lean`. CI checks it against the
corpus at [CORPUS_PIN](../CORPUS_PIN) for the kinds in [CORPUS_KINDS](../CORPUS_KINDS):

```console
git clone https://github.com/gijzelaerr/s7-lean .corpus && git -C .corpus checkout "$(cat CORPUS_PIN)"
python .corpus/integration/conformance.py check-oracle --kinds "$(cat CORPUS_KINDS)" build/s7-decode-oracle
```

Strictness that only the Lean model has (rejecting inputs python-snap7 accepts) lives in the oracle
(`tools/oracle_*.c`); the library stays as lenient as python-snap7.

## python-snap7

The integration tests need python-snap7 at [SNAP7_PIN](../SNAP7_PIN):

```console
python -m pip install "python-snap7 @ git+https://github.com/gijzelaerr/python-snap7@$(cat SNAP7_PIN)"
python integration/request_vectors.py --check   # request bytes vs python-snap7's S7Protocol
python integration/run.py                       # client, s7-cli, s7-server, Partner interop
```

`run.py` runs the C emulator test (`tests/emulator_test.c`) against python-snap7's server and against
`s7-server`, python-snap7's client against `s7-server`, python-snap7's Partner against the C partner both
ways, and the `s7-cli` contract checks (`integration/cli.py`). The delete request deliberately differs
from python-snap7 (it follows Snap7 and s7-lean); `tests/test_requests.c` lists it.

## Native Snap7

`integration/snap7_compat.py` builds Snap7 (davenardella/snap7, the revision s7-lean pins) from source and runs
s7-c's client against Snap7's server and `s7-server`'s emulator, Snap7's client against both, and Partner
BSEND/BRECV between s7-c and Snap7 both ways (`integration/native_snap7/`). Every check must pass except uploads and
downloads against Snap7's server, which does not implement them. A passive Snap7 partner always listens on port
102, so CI runs it as root; `S7_SNAP7_PARTNERS=0` skips the partner checks. [snap7.md](snap7.md) compares the two
libraries.

```console
sudo python3 integration/snap7_compat.py
```

## Stress test

`integration/stress.py` puts the client behind a proxy that delays, drops, repeats and damages the replies of the
python-snap7 emulator, and checks that it never hangs, crashes or returns data of the wrong size, and that it recovers
(CI runs it once a week, not on pull requests):

```console
python integration/stress.py -- build/s7-stress
```

## Conventions

- C11 without extensions, `-Wall -Wextra -Wpedantic -Wconversion -Werror`; C++17 for the wrapper.
- Decoders never read outside their input; every public function checks its arguments.
- Commits and pull requests carry no AI attribution.

## Releases

Set `VERSION` in `project()` in `CMakeLists.txt`, rename the `Unreleased` section of `CHANGELOG.md` to that
version, merge, and push the tag `vX.Y.Z`. The `Release` workflow builds and tests on Linux, macOS and Windows,
checks that the tag matches the installed `s7/version.h`, and publishes a GitHub release with the source
archive, an installed tree (library, headers, CMake package, pkg-config file, `s7-cli` and `s7-server`) per
platform, `SHA256SUMS` and the changelog section as notes. It needs no secrets. A pull request that changes the
workflow runs its build jobs as a dry run.
