# s7-c and Snap7

[Snap7](https://snap7.sourceforge.net/) (davenardella/snap7) is the C++ library with a C API (`Cli_*`, `Srv_*`,
`Par_*`) that python-snap7 started as a wrapper for. s7-c speaks the same protocol, classic S7 over ISO-on-TCP,
but is a separate C11 implementation that follows python-snap7's pure-Python rewrite, with no dependencies and a
header-only C++17 wrapper. Its codecs are checked against s7-lean's conformance corpus, and
`integration/snap7_compat.py` checks it against Snap7 itself in CI (see [development.md](development.md)).

## Compatibility

On the wire the two interoperate: s7-c's client against Snap7's server, Snap7's client against `s7-server`, and
Partner BSEND/BRECV between them in both directions and both active/passive pairings all pass, with the bytes
read back compared with the bytes written. The one exception is on Snap7's side: Snap7's server does not
implement upload or download and refuses both, whichever client asks.

## Client API

| Snap7 | s7-c |
|---|---|
| `Cli_Create`, `Cli_Destroy` | `s7_client_new`, `s7_client_free` |
| `Cli_ConnectTo`, `Cli_Connect`, `Cli_SetConnectionParams`, `Cli_SetConnectionType` | `s7_client_connect` with `s7_connect_options` (host, port, rack, slot, connection type, TSAPs, PDU size, timeout, route) |
| `Cli_Disconnect`, `Cli_GetConnected`, `Cli_GetPduLength` | `s7_client_disconnect`, `s7_client_connected`, `s7_client_pdu_length` |
| `Cli_GetParam`, `Cli_SetParam` | `s7_connect_options`, `s7_client_set_timeout` |
| `Cli_ReadArea`, `Cli_WriteArea` | `s7_client_read_area`, `s7_client_write_area` |
| `Cli_DBRead`/`DBWrite`, `EBRead`/`EBWrite`, `ABRead`/`ABWrite`, `MBRead`/`MBWrite`, `TMRead`/`TMWrite`, `CTRead`/`CTWrite` | `s7_client_db_read`/`_write`, `eb_`, `ab_`, `mb_`, `tm_`, `ct_` |
| `Cli_ReadMultiVars`, `Cli_WriteMultiVars` | `s7_client_read_multi` (through the read optimizer), `s7_client_write_multi` |
| `Cli_DBGet`, `Cli_DBFill` | `s7_client_db_get`, `s7_client_db_fill` |
| `Cli_ListBlocks`, `Cli_ListBlocksOfType`, `Cli_GetAgBlockInfo` | `s7_client_list_blocks`, `s7_client_list_blocks_of_type`, `s7_client_get_block_info` |
| `Cli_Upload`, `Cli_FullUpload`, `Cli_Download`, `Cli_Delete` | `s7_client_upload`, `s7_client_full_upload`, `s7_client_download`, `s7_client_delete` |
| `Cli_ReadSZL`, `Cli_ReadSZLList` | `s7_client_read_szl`, `s7_client_read_szl_list` |
| `Cli_GetCpuInfo`, `Cli_GetCpInfo`, `Cli_GetOrderCode`, `Cli_GetProtection`, `Cli_GetPlcStatus` | `s7_client_get_cpu_info`, `get_cp_info`, `get_order_code`, `get_protection`, `get_cpu_state` |
| `Cli_GetPlcDateTime`, `Cli_SetPlcDateTime`, `Cli_SetPlcSystemDateTime` | `s7_client_get_plc_datetime`, `set_plc_datetime`, `set_plc_system_datetime` |
| `Cli_PlcStop`, `Cli_PlcHotStart`, `Cli_PlcColdStart`, `Cli_Compress`, `Cli_CopyRamToRom` | `s7_client_plc_stop`, `plc_hot_start`, `plc_cold_start`, `compress`, `copy_ram_to_rom` |
| `Cli_SetSessionPassword`, `Cli_ClearSessionPassword` | `s7_client_set_session_password`, `clear_session_password` |
| `Cli_IsoExchangeBuffer` | `s7_client_exchange` |
| `Cli_GetLastError`, `Cli_ErrorText` | the returned `s7_status`, `s7_status_string`, `s7_client_last_plc_error` |

Only Snap7 has:

- the asynchronous client calls (`Cli_As*`, `Cli_CheckAsCompletion`, `Cli_WaitAsCompletion`, `Cli_SetAsCallback`):
  s7-c's client is blocking; run it on a thread of your own;
- `Cli_GetPgBlockInfo`, which reads the header of a block in memory;
- `Cli_GetExecTime`.

Only s7-c has:

- routed connections (another S7 subnet through the CPU), IPv6 and host names;
- tags in PLC4X and nodeS7 syntax with typed values (`s7_client_read_tag`, `s7_client_write_tag`), typed DB
  access (`s7_client_db_read_int` and the others) and DB specifications;
- the diagnostic buffer (`s7_client_read_diagnostic_buffer`), the process image partitions (SZL 0x0025) and forcing bits;
- every codec usable without I/O.

## Server

Snap7's server (`Srv_*`) and s7-c's (`s7/server_io.h`) both serve registered areas, SZL, the clock, PLC control and
block lists. They differ in:

- upload and download: s7-c's server uploads a DB as a block (compact header, MC7 code, footer) and accepts a
  downloaded block back; Snap7's refuses both;
- events and callbacks: Snap7's server has an event queue and mask (`Srv_PickEvent`, `Srv_SetMask`), event and
  read/write callbacks (`Srv_SetEventsCallback`, `Srv_SetRWAreaCallback`) and area locks (`Srv_LockArea`); s7-c's
  has none, and copies bytes in and out of its areas with `s7_server_read_area` and `s7_server_write_area`;
- SZL: Snap7's server offers more SZL IDs (112, against 7 in s7-c's, which are python-snap7's).

## Partner

Both have active and passive partners with BSEND/BRECV, synchronous and asynchronous, and send and receive
callbacks. s7-c also has USEND (`s7_partner_u_send`) and takes the TCP port for either side; a passive Snap7
partner always listens on port 102.

## Not in Snap7 at all

s7-c also has a LOGO! client, an S7-200 PPI client over a serial port, PROFINET DCP discovery and `s7-cli`.
