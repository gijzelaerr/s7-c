/**
 * @file
 * Status codes of every s7-c function, and the byte strings the library hands back.
 */
#ifndef S7_STATUS_H
#define S7_STATUS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The result of every s7-c function that can fail. */
typedef enum s7_status {
    S7_OK = 0,
    S7_ERR_TRUNCATED = -1,      /**< the input ends inside a value */
    S7_ERR_MALFORMED = -2,      /**< a field of the input is invalid, or bytes are left over */
    S7_ERR_RANGE = -3,          /**< a value does not fit the field that carries it */
    S7_ERR_ARGUMENT = -4,       /**< the caller passed an invalid argument */
    S7_ERR_NO_MEMORY = -5,      /**< an allocation failed */
    S7_ERR_IO = -6,             /**< a socket or serial port operation failed */
    S7_ERR_TIMEOUT = -7,        /**< the peer did not answer in time */
    S7_ERR_CLOSED = -8,         /**< the peer closed the connection */
    S7_ERR_PROTOCOL = -9,       /**< the peer broke the protocol (framing, reference, function) */
    S7_ERR_PLC = -10,           /**< the PLC refused the request; see the client's last PLC error */
    S7_ERR_NOT_CONNECTED = -11, /**< the client or partner has no connection */
    S7_ERR_AUTH = -12,          /**< the PLC refused the session password, or access is protected */
    S7_ERR_UNSUPPORTED = -13,   /**< a valid request this library or the peer does not handle */
    S7_ERR_BUSY = -14           /**< an asynchronous operation is still running */
} s7_status;

/** A short English description of a status, never NULL. */
const char *s7_status_string(s7_status status);

/** The version of the library that is linked, "MAJOR.MINOR.PATCH"; compare it with
 * S7_VERSION_STRING in s7/version.h to catch a header/library mismatch. */
const char *s7_version(void);

/** Bytes the library allocated for the caller; release them with s7_bytes_free().
 * An empty result has data NULL and size 0. */
typedef struct s7_bytes {
    uint8_t *data;
    size_t size;
} s7_bytes;

/** Release the bytes of a result and set it to empty. Safe on an empty result. */
void s7_bytes_free(s7_bytes *bytes);

#ifdef __cplusplus
}
#endif

#endif
