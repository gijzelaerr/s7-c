/**
 * @file
 * The SZL records python-snap7's typed getters read (`snap7.szl`): CPU info (SZL 0x001C), CPU
 * state (0x0424), CP info (0x0131), order code (0x0011), protection (0x0232), and the
 * diagnostic buffer (0x00A0).
 *
 * Except for the diagnostic buffer, these take the bytes read_szl returns, the partial-list
 * header (LENTHDR, N_DR) included, and are lenient as python-snap7 is: a field the bytes do not
 * reach keeps its zero default.
 */
#ifndef S7_SZL_H
#define S7_SZL_H

#include <stddef.h>
#include <stdint.h>

#include "s7/protocol.h"
#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** SZL 0x001C: texts up to their first zero byte (python-snap7's S7CpuInfo). */
typedef struct s7_cpu_info {
    char module_type_name[33];
    char serial_number[25];
    char as_name[25];
    char copyright[27];
    char module_name[25];
} s7_cpu_info;
void s7_parse_cpu_info(const uint8_t *data, size_t size, s7_cpu_info *info);

/** The CPU states python-snap7 reports. */
typedef enum s7_cpu_status {
    S7_CPU_STATUS_UNKNOWN = 0,
    S7_CPU_STATUS_STOP = 4,
    S7_CPU_STATUS_RUN = 8
} s7_cpu_status;
/** SZL 0x0424: RUN when the requested-mode nibble of byte 7 is 8, UNKNOWN for a zero byte,
 * STOP otherwise; S7_ERR_TRUNCATED below 8 bytes. */
s7_status s7_parse_cpu_state(const uint8_t *data, size_t size, s7_cpu_status *status);
/** "S7CpuStatusRun", "S7CpuStatusStop" or "S7CpuStatusUnknown", as python-snap7 names them. */
const char *s7_cpu_status_string(s7_cpu_status status);

/** SZL 0x0131 index 1 (python-snap7's S7CpInfo). */
typedef struct s7_cp_info {
    uint16_t max_pdu_length;
    uint16_t max_connections;
    uint32_t max_mpi_rate;
    uint32_t max_bus_rate;
} s7_cp_info;
void s7_parse_cp_info(const uint8_t *data, size_t size, s7_cp_info *info);

/** SZL 0x0011: the order code (MLFB) and the firmware version (python-snap7's S7OrderCode). */
typedef struct s7_order_code {
    char code[21];
    uint8_t v1, v2, v3;
} s7_order_code;
/** Prefers the firmware record 0x0007, falls back to the catalog records 0x0001/0x0002 and,
 * for S7-300 text replies, to the text after "6ES7". */
void s7_parse_order_code(const uint8_t *data, size_t size, s7_order_code *order_code);

/** SZL 0x0232 index 4 (python-snap7's S7Protection). */
typedef struct s7_protection {
    uint16_t sch_schal, sch_par, sch_rel, bart_sch, anl_sch;
} s7_protection;
void s7_parse_protection(const uint8_t *data, size_t size, s7_protection *protection);

/** One diagnostic buffer record: event ID, event information, DATE_AND_TIME time stamp. */
typedef struct s7_diag_entry {
    uint16_t event_id;
    uint8_t info[10];
    uint8_t timestamp[8];
} s7_diag_entry;
/** The records of an SZL xyA0 reply: the record length must be 20 and the records fill the data
 * exactly. `entries` has room for szl->record_count entries. */
s7_status s7_parse_diagnostic_buffer(const s7_szl *szl, s7_diag_entry *entries, size_t *count);

#ifdef __cplusplus
}
#endif

#endif
