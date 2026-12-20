"""python-snap7's Partner against the C partner (s7-partner-peer), both ways round.

The C peer echoes one BSEND block and one USEND frame; this script sends them and checks the echo.
python-snap7's passive Partner only accepts when ``running`` is set before ``start_to`` (its accept
thread checks the flag before start_to sets it), so the script sets it.
"""

from __future__ import annotations

import os
import pathlib
import socket
import subprocess
import sys
import time

from snap7.partner import Partner

ROOT = pathlib.Path(__file__).resolve().parent.parent
BLOCK = bytes((i * 7 + 1) & 0xFF for i in range(3000))  # several data units at PDU 480
ITEMS = (b"first", b"second!", b"3")


def peer_command() -> list[str]:
    build = pathlib.Path(os.environ.get("S7_BUILD") or ROOT / "build")
    for candidate in (build / "s7-partner-peer", build / "Debug" / "s7-partner-peer.exe", build / "Release" / "s7-partner-peer.exe"):
        if candidate.exists():
            return [str(candidate)]
    raise SystemExit(f"missing s7-partner-peer in {build}")


def exchange(partner: Partner) -> None:
    deadline = time.monotonic() + 10
    while not partner.connected:
        if time.monotonic() > deadline:
            raise AssertionError("the partners did not connect")
        time.sleep(0.01)
    partner.r_id = 0x10
    partner.set_send_data(BLOCK)
    assert partner.b_send() == 0
    assert partner.b_recv() == 0, "no BSEND echo"
    assert partner.get_recv_data() == BLOCK, "BSEND echo differs"
    assert partner.get_recv_r_id() == 0x11
    partner.r_id = 0x20
    partner.set_u_send_data(*ITEMS)
    assert partner.u_send(len(ITEMS)) == 0
    assert partner.b_recv() == 0, "no USEND echo"
    d1, d2, d3, d4, count = partner.get_u_recv_data()
    assert count == 3 and (d1, d2, d3) == tuple(reversed(ITEMS)), (d1, d2, d3, count)
    assert partner.get_recv_r_id() == 0x21


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def python_active() -> None:
    peer = subprocess.Popen([*peer_command(), "passive"], stdout=subprocess.PIPE, text=True)
    try:
        assert peer.stdout is not None
        line = peer.stdout.readline().split()
        assert len(line) == 2 and line[0] == "PORT", line
        partner = Partner(active=True)
        partner.port = int(line[1])
        partner.start_to("127.0.0.1", "127.0.0.1", 0x0100, 0x0102)
        try:
            exchange(partner)
        finally:
            partner.stop()
        assert peer.wait(timeout=30) == 0
    finally:
        if peer.poll() is None:
            peer.kill()


def python_passive() -> None:
    port = free_port()
    partner = Partner(active=False)
    partner.port = port
    partner.running = True
    partner.start_to("127.0.0.1", "", 0x0102, 0x0100)
    peer = subprocess.Popen([*peer_command(), "active", str(port)], stdout=subprocess.PIPE, text=True)
    try:
        exchange(partner)
        assert peer.wait(timeout=30) == 0
    finally:
        partner.stop()
        if peer.poll() is None:
            peer.kill()


def main() -> int:
    python_active()
    python_passive()
    print("python-snap7's Partner interoperates with the C partner both ways")
    return 0


if __name__ == "__main__":
    sys.exit(main())
