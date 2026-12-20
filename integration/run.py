"""Run the C emulator test and the s7-cli checks against python-snap7's server emulator.

python-snap7 must be importable (CI installs the commit in SNAP7_PIN). Build first; the
build directory is ``build`` unless S7_BUILD names another one.
"""

import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main() -> int:
    build = pathlib.Path(os.environ.get("S7_BUILD") or ROOT / "build")
    emulator = subprocess.Popen(
        [sys.executable, str(ROOT / "integration" / "emulator.py")],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
    )
    try:
        assert emulator.stdout is not None
        line = emulator.stdout.readline().split()
        if len(line) != 2 or line[0] != "PORT":
            print("the emulator did not start", file=sys.stderr)
            return 1
        env = dict(os.environ, S7_EMULATOR=f"127.0.0.1:{line[1]}")
        status = subprocess.call(
            ["ctest", "--test-dir", str(build), "-C", os.environ.get("S7_CONFIG", "Debug"), "--output-on-failure", "-R", "emulator"],
            env=env,
        )
        if status != 0:
            return status
    finally:
        if emulator.stdin is not None:
            emulator.stdin.close()
        emulator.wait(timeout=30)
    return subprocess.call([sys.executable, str(ROOT / "integration" / "cli.py")], cwd=ROOT)


if __name__ == "__main__":
    sys.exit(main())
