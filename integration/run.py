"""Run the C emulator test and the s7-cli checks against python-snap7's server emulator, then the C
emulator test and python-snap7's client against s7-server, the C emulator, and python-snap7's Partner
against the C partner.

python-snap7 must be importable (CI installs the commit in SNAP7_PIN). Build first; the build
directory is ``build`` unless S7_BUILD names another one. Each suite gets a fresh server: the
checks change memory and the CPU state.
"""

import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def find(build: pathlib.Path, name: str) -> str:
    for candidate in (build / name, build / "Debug" / f"{name}.exe", build / "Release" / f"{name}.exe", build / f"{name}.exe"):
        if candidate.exists():
            return str(candidate)
    found = shutil.which(name, path=str(build))
    if found:
        return found
    raise SystemExit(f"missing {name} in {build}; build first or set S7_BUILD")


def with_server(command: list[str], suite: list[str]) -> int:
    server = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        assert server.stdout is not None
        line = server.stdout.readline().split()
        if len(line) != 2 or line[0] != "PORT":
            print(f"{command[-1]} did not start", file=sys.stderr)
            return 1
        env = dict(os.environ, S7_EMULATOR=f"127.0.0.1:{line[1]}")
        return subprocess.call(suite, env=env, cwd=ROOT)
    finally:
        if server.stdin is not None:
            server.stdin.close()
        server.wait(timeout=30)


def main() -> int:
    build = pathlib.Path(os.environ.get("S7_BUILD") or ROOT / "build")
    emulator_test = [find(build, "s7-test-emulator")]
    python_emulator = [sys.executable, str(ROOT / "integration" / "emulator.py")]
    c_server = [find(build, "s7-server")]
    suites = [
        (python_emulator, emulator_test),
        (c_server, emulator_test),
        (c_server, [sys.executable, str(ROOT / "integration" / "python_client.py")]),
    ]
    for server, suite in suites:
        status = with_server(server, suite)
        if status != 0:
            return status
    status = subprocess.call([sys.executable, str(ROOT / "integration" / "partner_interop.py")], cwd=ROOT)
    if status != 0:
        return status
    env = dict(os.environ, S7_CLI=os.environ.get("S7_CLI") or find(build, "s7-cli"))
    return subprocess.call([sys.executable, str(ROOT / "integration" / "cli.py")], cwd=ROOT, env=env)


if __name__ == "__main__":
    sys.exit(main())
