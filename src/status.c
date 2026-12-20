#include <stdlib.h>

#include "s7/status.h"
#include "s7/version.h"

const char *s7_status_string(s7_status status) {
    switch (status) {
    case S7_OK: return "success";
    case S7_ERR_TRUNCATED: return "input ends inside a value";
    case S7_ERR_MALFORMED: return "malformed input";
    case S7_ERR_RANGE: return "value out of range";
    case S7_ERR_ARGUMENT: return "invalid argument";
    case S7_ERR_NO_MEMORY: return "out of memory";
    case S7_ERR_IO: return "I/O error";
    case S7_ERR_TIMEOUT: return "timed out";
    case S7_ERR_CLOSED: return "connection closed by the peer";
    case S7_ERR_PROTOCOL: return "protocol error";
    case S7_ERR_PLC: return "the PLC refused the request";
    case S7_ERR_NOT_CONNECTED: return "not connected";
    case S7_ERR_AUTH: return "access refused";
    case S7_ERR_UNSUPPORTED: return "not supported";
    case S7_ERR_BUSY: return "an asynchronous operation is running";
    }
    return "unknown status";
}

const char *s7_version(void) { return S7_VERSION_STRING; }

void s7_bytes_free(s7_bytes *bytes) {
    if (bytes == NULL) return;
    free(bytes->data);
    bytes->data = NULL;
    bytes->size = 0;
}
