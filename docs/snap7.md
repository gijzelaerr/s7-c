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
| `Cli_AsReadArea`, `Cli_AsWriteArea`, `Cli_AsDBRead`/`AsDBWrite`, `AsEB*`, `AsAB*`, `AsMB*`, `AsTM*`, `AsCT*` | `s7_client_as_read_area`, `s7_client_as_write_area`, `s7_client_as_db_read`/`_write`, `as_eb_`, `as_ab_`, `as_mb_`, `as_tm_`, `as_ct_` |
| `Cli_AsDBGet`, `Cli_AsDBFill`, `Cli_AsReadSZL`, `Cli_AsReadSZLList`, `Cli_AsListBlocksOfType` | `s7_client_as_db_get`, `as_db_fill`, `as_read_szl`, `as_read_szl_list`, `as_list_blocks_of_type` |
| `Cli_AsUpload`, `Cli_AsFullUpload`, `Cli_AsDownload`, `Cli_AsCopyRamToRom`, `Cli_AsCompress` | `s7_client_as_upload`, `as_full_upload`, `as_download`, `as_copy_ram_to_rom`, `as_compress` |
| `Cli_CheckAsCompletion`, `Cli_WaitAsCompletion`, `Cli_SetAsCallback` | `s7_client_check_as_completion`, `s7_client_wait_as_completion`, `s7_client_set_as_callback` |
| `Cli_GetPgBlockInfo` | `s7_decode_pg_block_info` (no client needed) |
| `Cli_GetExecTime` | `s7_client_exec_time` |

An asynchronous job runs on a thread of its own, as in Snap7; while it runs, the other calls on that client return
`S7_ERR_BUSY` (Snap7's `errCliJobPending`). The completion callback gets Snap7's operation codes (`s7_client_op`).

`s7_decode_pg_block_info` accepts the blocks Snap7's `Cli_GetPgBlockInfo` accepts and reads the same fields
(`integration/snap7_compat.py` compares them), with two differences: it reads the 2-byte local data and SBB
lengths as words (Snap7 swaps them as 4-byte values, so it reports them shifted left by 16 bits), and it refuses a
block whose footer would overlap the code rather than read the footer from there. The dates are the header's 6
bytes, as `s7_decode_block_info` gives them, where Snap7 writes `YYYY/MM/DD` in local time.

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
- events: both have an event queue (`Srv_PickEvent`, `Srv_ClearEvents`; `s7_server_pick_event`,
  `s7_server_clear_events`), an events callback and a read events callback (`s7_server_set_events_callback`,
  `s7_server_set_read_events_callback`), the event and log masks (`s7_server_get_mask`, `s7_server_set_mask`) and
  event texts (`s7_server_event_text`). s7-c reports python-snap7's events: server start and stop, clients added,
  refused, failed and gone, and each item read or written successfully, with python-snap7's `SrvArea` code in
  `param1` where Snap7 puts the wire area code; Snap7 also reports PDU negotiation, SZL, clock, control, directory
  and security requests, and failed items;
- area locks (`Srv_LockArea`, `Srv_UnlockArea`; `s7_server_lock_area`, `s7_server_unlock_area`) and the read/write
  callback that serves areas without registering them (`Srv_SetRWAreaCallback`; `s7_server_set_rw_area_callback`),
  in both;
- s7-c copies bytes in and out of its areas with `s7_server_read_area` and `s7_server_write_area`, where a Snap7
  program shares the area's memory with the server;
- SZL: Snap7's server offers more SZL IDs (112, against 7 in s7-c's, which are python-snap7's).

## Partner

Both have active and passive partners with BSEND/BRECV, synchronous and asynchronous, and send and receive
callbacks. s7-c also has USEND (`s7_partner_u_send`) and takes the TCP port for either side; a passive Snap7
partner always listens on port 102.

## Not in Snap7 at all

s7-c also has a LOGO! client, an S7-200 PPI client over a serial port, PROFINET DCP discovery and `s7-cli`.
