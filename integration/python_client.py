"""Run python-snap7's client against s7-server (the C emulator) at S7_EMULATOR=host:port.

The server holds the areas of emulator.py; the checks leave the CPU in RUN.
"""

import os
import sys

import snap7
from snap7.type import Area, Block


def main() -> int:
    host, port = os.environ["S7_EMULATOR"].rsplit(":", 1)
    client = snap7.Client()
    client.connect(host, 0, 2, int(port))
    try:
        assert client.get_pdu_length() == 480
        assert bytes(client.db_read(1, 0, 1024)) == bytes(range(256)) * 4
        data = bytes((i * 13) & 0xFF for i in range(4000))
        client.db_write(2, 100, bytearray(data))
        assert bytes(client.db_read(2, 100, len(data))) == data
        client.mb_write(0, 4, bytearray(b"\x01\x02\x03\x04"))
        assert bytes(client.mb_read(0, 4)) == b"\x01\x02\x03\x04"
        client.write_area(Area.CT, 0, 3, bytearray(b"\x00\x42"))
        assert bytes(client.read_area(Area.CT, 0, 3, 1)) == b"\x00\x42"
        assert client.get_cpu_state() == "S7CpuStatusRun"
        client.plc_stop()
        assert client.get_cpu_state() == "S7CpuStatusStop"
        client.plc_cold_start()
        assert client.get_cpu_state() == "S7CpuStatusRun"
        info = client.get_cpu_info()
        assert info.ModuleTypeName
        order = client.get_order_code()
        assert order.OrderCode.startswith(b"6ES7")
        client.get_cp_info()
        client.get_plc_datetime()
        blocks = client.list_blocks()
        assert blocks.DBCount >= 3
        assert 1 in list(client.list_blocks_of_type(Block.DB, 100))
        block_info = client.get_block_info(Block.DB, 1)
        assert block_info.BlkNumber == 1
        uploaded = client.upload(1)
        assert len(uploaded) > 0
        full = client.full_upload(Block.DB, 1)
        assert len(full[0]) >= len(uploaded)
        client.download(bytearray(bytes(36) + bytes(range(20))), 3)
        assert bytes(client.db_read(3, 36, 20)) == bytes(range(20))
        client.set_session_password("secret")
        client.clear_session_password()
        client.compress(1000)
        client.copy_ram_to_rom(1000)
        szl = client.read_szl_list()
        assert len(szl) > 0
    finally:
        client.disconnect()
    print("python-snap7's client passed against s7-server")
    return 0


if __name__ == "__main__":
    sys.exit(main())
