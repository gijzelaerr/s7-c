/* TPKT/COTP data transfer on a connected socket, shared by the client and the partner. */
#ifndef S7_ISO_IO_H
#define S7_ISO_IO_H

#include "net.h"
#include "s7/iso.h"
#include "s7/protocol.h"

/* Send one TPDU in a TPKT frame. */
s7_status s7_iso_send_tpdu(s7_socket s, const uint8_t *tpdu, size_t size, int timeout_ms);
/* Receive one TPKT frame, all of it within timeout_ms; *tpdu gets its payload. */
s7_status s7_iso_recv_tpdu(s7_socket s, s7_bytes *tpdu, int timeout_ms);
/* Send one S7 PDU in a COTP data TPDU. */
s7_status s7_iso_send_pdu(s7_socket s, const uint8_t *pdu, size_t size, int timeout_ms);
/* Send S7 PDUs, each in a COTP data TPDU of its own, with as few writes as the socket allows. */
s7_status s7_iso_send_pdus(s7_socket s, const s7_bytes *pdus, size_t count, int timeout_ms);
/* Receive one S7 PDU, joining data TPDUs up to the end of the TSDU (at most 1 MiB), all within timeout_ms.
   A frame that is not a data TPDU is S7_ERR_PROTOCOL. */
s7_status s7_iso_recv_pdu(s7_socket s, s7_bytes *pdu, int timeout_ms);

#endif
