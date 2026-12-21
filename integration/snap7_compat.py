"""Check s7-c against native Snap7 (davenardella/snap7, the revision s7-lean pins).

Builds Snap7's library from source at REVISION, then integration/native_snap7/ against it and the s7-c library, and
runs: s7-c's client against Snap7's server and s7-server's emulator, Snap7's client against both, and Partner
BSEND/BRECV between s7-c and Snap7 in both directions and both active/passive pairings. Every check must pass,
except the uploads and downloads against Snap7's server, which does not implement them (s7_server.cpp: "Upload is
not implemented"). Linux and macOS; a passive Snap7 partner always listens on port 102, so the partner checks need
the right to bind it (run as root, or set S7_SNAP7_PARTNERS=0 to skip them).

Build s7-c first; the build directory is ``build`` unless S7_BUILD names another one.
"""

import os
import pathlib
import platform
import shutil
import socket
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
REVISION = "30f37da3114024a71ba93f7fd855c680b97a406f"
SOURCES = (
    "sys/snap_msgsock.cpp",
    "sys/snap_sysutils.cpp",
    "sys/snap_tcpsrvr.cpp",
    "sys/snap_threads.cpp",
    "core/s7_client.cpp",
    "core/s7_isotcp.cpp",
    "core/s7_partner.cpp",
    "core/s7_peer.cpp",
    "core/s7_server.cpp",
    "core/s7_text.cpp",
    "core/s7_micro_client.cpp",
    "lib/snap7_libmain.cpp",
)
# Snap7's server answers every upload and download with "function not authorized" (it does not implement them).
SNAP7_SERVER_REFUSES = {
    ("s7-c client", "full_upload DB1"),
    ("s7-c client", "upload DB1"),
    ("s7-c client", "download synthetic DB1 (hdr+16 B MC7+footer)"),
    ("Snap7 client", "Cli_FullUpload DB1"),
    ("Snap7 client", "Cli_Upload DB1"),
    ("Snap7 client", "Cli_Download synthetic DB1 (hdr+16 B MC7+footer)"),
}
SKIPPED_AFTER_REFUSAL = {
    ("s7-c client", "download DB1 (as uploaded)"),
    ("Snap7 client", "Cli_Download DB1 (as uploaded)"),
}


def run(command: list[str], cwd: pathlib.Path | None = None) -> None:
    subprocess.run(command, cwd=cwd, check=True)


def build(build_dir: pathlib.Path) -> pathlib.Path:
    work = build_dir / "snap7-compat"
    source = work / "snap7"
    if not (source / ".git").exists():
        shutil.rmtree(source, ignore_errors=True)
        run(["git", "clone", "--quiet", "https://github.com/davenardella/snap7.git", str(source)])
    run(["git", "-C", str(source), "checkout", "--quiet", REVISION])
    cxx = os.environ.get("CXX", "c++")
    cc = os.environ.get("CC", "cc")
    library = work / "libsnap7.a"
    objects = []
    for name in SOURCES:
        obj = work / (pathlib.Path(name).stem + ".o")
        run([cxx, "-std=c++11", "-O2", "-fPIC", "-pthread", "-w", "-I", "src/sys", "-I", "src/core", "-I", "src/lib",
             "-c", f"src/{name}", "-o", str(obj)], cwd=source)
        objects.append(str(obj))
    library.unlink(missing_ok=True)
    run(["ar", "rcs", str(library), *objects])
    here = ROOT / "integration" / "native_snap7"
    wrapper = source / "release" / "wrappers" / "c-cpp"
    run([cc, "-std=c11", "-O1", "-Wall", "-I", str(ROOT / "include"), "-I", str(build_dir / "include"),
         "-c", str(here / "s7c_side.c"), "-o", str(work / "s7c_side.o")])
    run([cxx, "-std=c++17", "-O1", "-I", str(wrapper), "-c", str(here / "snap7_side.cpp"), "-o", str(work / "snap7_side.o")])
    binary = work / "snap7-compat"
    run([cxx, "-std=c++17", "-O1", str(here / "main.cpp"), str(work / "s7c_side.o"), str(work / "snap7_side.o"),
         str(build_dir / "libs7.a"), str(library), "-pthread", "-o", str(binary)])
    return binary


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def main() -> int:
    if platform.system() not in ("Linux", "Darwin"):
        print("snap7_compat.py runs on Linux and macOS only")
        return 0
    build_dir = pathlib.Path(os.environ.get("S7_BUILD", ROOT / "build")).resolve()
    binary = build(build_dir)
    modes = ["clients"] + (["partners"] if os.environ.get("S7_SNAP7_PARTNERS", "1") != "0" else [])
    failures = 0
    checks = 0
    for mode in modes:
        # Snap7 writes block dates in local time; s7-c's side writes them in UTC
        env = dict(os.environ, TZ="UTC")
        output = subprocess.run([str(binary), mode, str(free_port())], capture_output=True, text=True, timeout=600, env=env)
        for line in output.stdout.splitlines():
            suite, operation, server, result = line.split("\t")
            checks += 1
            key = (suite, operation)
            if server == "Snap7 server" and key in SNAP7_SERVER_REFUSES:
                ok = result.startswith("FAIL")
            elif server == "Snap7 server" and key in SKIPPED_AFTER_REFUSAL:
                ok = result.startswith("skipped")
            else:
                ok = result.startswith("OK") or result in ("STOP", "RUN")
            if not ok:
                failures += 1
            print(f"{'ok  ' if ok else 'FAIL'} {suite:12} | {server:26} | {operation}: {result}")
        if output.returncode != 0:
            print(f"snap7-compat {mode} exited with {output.returncode}: {output.stderr}", file=sys.stderr)
            failures += 1
    print(f"{checks - failures} of {checks} native Snap7 checks pass")
    return 1 if failures or checks == 0 else 0


if __name__ == "__main__":
    raise SystemExit(main())
