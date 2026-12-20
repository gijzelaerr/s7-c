/* PPI over a serial port and python-snap7's PPIClient. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE /* cfmakeraw, the higher baud rates */
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "s7/ppi_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buffer.h"
#include "s7/protocol.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

/* ---- serial port ---- */

struct s7_serial {
#ifdef _WIN32
    HANDLE handle;
#else
    int fd;
#endif
    int timeout_ms;
};

#ifdef _WIN32
s7_status s7_serial_open(const char *path, uint32_t baudrate, int timeout_ms, s7_serial **out) {
    if (!path || !out || baudrate == 0 || timeout_ms <= 0) return S7_ERR_ARGUMENT;
    char name[300];
    /* COM10 and above need the device namespace prefix; it works for all ports. */
    if (strncmp(path, "\\\\.\\", 4) == 0)
        snprintf(name, sizeof name, "%s", path);
    else
        snprintf(name, sizeof name, "\\\\.\\%s", path);
    HANDLE h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return S7_ERR_IO;
    DCB dcb;
    memset(&dcb, 0, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    COMMTIMEOUTS timeouts;
    memset(&timeouts, 0, sizeof timeouts);
    timeouts.ReadTotalTimeoutConstant = (DWORD)timeout_ms;
    timeouts.WriteTotalTimeoutConstant = (DWORD)timeout_ms;
    if (!GetCommState(h, &dcb)) goto fail;
    dcb.BaudRate = baudrate;
    dcb.ByteSize = 8;
    dcb.Parity = EVENPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = TRUE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    if (!SetCommState(h, &dcb) || !SetCommTimeouts(h, &timeouts)) goto fail;
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    s7_serial *s = calloc(1, sizeof *s);
    if (!s) {
        CloseHandle(h);
        return S7_ERR_NO_MEMORY;
    }
    s->handle = h;
    s->timeout_ms = timeout_ms;
    *out = s;
    return S7_OK;
fail:
    CloseHandle(h);
    return S7_ERR_IO;
}

void s7_serial_close(s7_serial *s) {
    if (!s) return;
    CloseHandle(s->handle);
    free(s);
}

static s7_status serial_write(void *context, const uint8_t *data, size_t size) {
    s7_serial *s = context;
    while (size > 0) {
        DWORD written = 0;
        if (!WriteFile(s->handle, data, (DWORD)size, &written, NULL)) return S7_ERR_IO;
        if (written == 0) return S7_ERR_TIMEOUT;
        data += written;
        size -= written;
    }
    return S7_OK;
}

static s7_status serial_read(void *context, uint8_t *data, size_t size) {
    s7_serial *s = context;
    while (size > 0) {
        DWORD got = 0;
        if (!ReadFile(s->handle, data, (DWORD)size, &got, NULL)) return S7_ERR_IO;
        if (got == 0) return S7_ERR_TIMEOUT;
        data += got;
        size -= got;
    }
    return S7_OK;
}
#else
static speed_t speed_of(uint32_t baudrate) {
    switch (baudrate) {
    case 1200: return B1200;
    case 2400: return B2400;
    case 4800: return B4800;
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
#ifdef B187500
    case 187500: return B187500;
#endif
    default: return 0;
    }
}

s7_status s7_serial_open(const char *path, uint32_t baudrate, int timeout_ms, s7_serial **out) {
    if (!path || !out || timeout_ms <= 0) return S7_ERR_ARGUMENT;
    speed_t speed = speed_of(baudrate);
    if (speed == 0) return S7_ERR_ARGUMENT;
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) return S7_ERR_IO;
    struct termios t;
    if (tcgetattr(fd, &t) != 0) {
        close(fd);
        return S7_ERR_IO;
    }
    cfmakeraw(&t);
    t.c_cflag &= (tcflag_t)~(CSIZE | CSTOPB | PARODD | CRTSCTS);
    t.c_cflag |= (tcflag_t)(CS8 | PARENB | CLOCAL | CREAD);
    t.c_iflag &= (tcflag_t)~(IXON | IXOFF | IXANY);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    cfsetispeed(&t, speed);
    cfsetospeed(&t, speed);
    if (tcsetattr(fd, TCSANOW, &t) != 0) {
        close(fd);
        return S7_ERR_IO;
    }
    tcflush(fd, TCIOFLUSH);
    s7_serial *s = calloc(1, sizeof *s);
    if (!s) {
        close(fd);
        return S7_ERR_NO_MEMORY;
    }
    s->fd = fd;
    s->timeout_ms = timeout_ms;
    *out = s;
    return S7_OK;
}

void s7_serial_close(s7_serial *s) {
    if (!s) return;
    close(s->fd);
    free(s);
}

static s7_status wait_fd(int fd, short events, int timeout_ms) {
    struct pollfd p = {fd, events, 0};
    int r;
    do {
        r = poll(&p, 1, timeout_ms);
    } while (r < 0 && errno == EINTR);
    if (r < 0) return S7_ERR_IO;
    return r == 0 ? S7_ERR_TIMEOUT : S7_OK;
}

static s7_status serial_write(void *context, const uint8_t *data, size_t size) {
    s7_serial *s = context;
    while (size > 0) {
        S7_TRY(wait_fd(s->fd, POLLOUT, s->timeout_ms));
        ssize_t n = write(s->fd, data, size);
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            return S7_ERR_IO;
        }
        data += n;
        size -= (size_t)n;
    }
    return S7_OK;
}

/* python-snap7 reads with pyserial's per-read timeout: each read call waits up to the timeout. */
static s7_status serial_read(void *context, uint8_t *data, size_t size) {
    s7_serial *s = context;
    while (size > 0) {
        S7_TRY(wait_fd(s->fd, POLLIN, s->timeout_ms));
        ssize_t n = read(s->fd, data, size);
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            return S7_ERR_IO;
        }
        if (n == 0) return S7_ERR_TIMEOUT;
        data += n;
        size -= (size_t)n;
    }
    return S7_OK;
}
#endif

s7_ppi_port s7_serial_port(s7_serial *s) {
    s7_ppi_port port = {s, serial_write, serial_read};
    return port;
}

/* ---- client ---- */

struct s7_ppi_client {
    s7_ppi_port port;
    s7_ppi_link link;
    uint16_t reference;
    uint16_t pdu_length;
    bool connected;
};

s7_ppi_client *s7_ppi_client_new(const s7_ppi_port *port, uint8_t station, uint8_t local_station, unsigned retries) {
    if (!port || station > 126 || local_station > 126 || retries < 1) return NULL;
    s7_ppi_client *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->port = *port;
    c->link.station = station;
    c->link.local_station = local_station;
    c->link.retries = retries;
    c->pdu_length = 240;
    return c;
}

void s7_ppi_client_free(s7_ppi_client *c) { free(c); }

uint16_t s7_ppi_client_pdu_length(const s7_ppi_client *c) { return c ? c->pdu_length : 0; }

static uint16_t next_reference(s7_ppi_client *c) {
    c->reference = (uint16_t)(c->reference + 1);
    if (c->reference == 0) c->reference = 1;
    return c->reference;
}

/* Exchange a request; *reply keeps the bytes *response points into. */
static s7_status exchange(s7_ppi_client *c, s7_bytes *request, s7_bytes *reply, s7_response *response) {
    s7_status st = s7_ppi_exchange(&c->port, &c->link, request->data, request->size, reply);
    s7_bytes_free(request);
    if (st != S7_OK) return st;
    if (s7_decode_response(reply->data, reply->size, response) != S7_OK) {
        s7_bytes_free(reply);
        return S7_ERR_PROTOCOL;
    }
    return S7_OK;
}

s7_status s7_ppi_client_connect(s7_ppi_client *c) {
    if (!c) return S7_ERR_ARGUMENT;
    c->connected = false;
    c->pdu_length = 240;
    uint16_t ref = next_reference(c);
    const s7_setup setup = {1, 1, 240};
    s7_bytes request, reply;
    s7_response response;
    S7_TRY(s7_encode_setup_communication(ref, &setup, &request));
    S7_TRY(exchange(c, &request, &reply, &response));
    s7_setup negotiated;
    s7_status st = s7_decode_setup_communication(&response, ref, &negotiated);
    s7_bytes_free(&reply);
    if (st != S7_OK) return st == S7_ERR_PLC ? st : S7_ERR_PROTOCOL;
    c->pdu_length = negotiated.pdu_length < 246 ? negotiated.pdu_length : 246;
    c->connected = true;
    return S7_OK;
}

static s7_word_length reply_length(s7_ppi_area area) { return s7_ppi_item_size(area) == 2 ? S7_WL_WORD : S7_WL_BYTE; }

s7_status s7_ppi_client_read_area(s7_ppi_client *c, s7_ppi_area area, uint32_t start, uint32_t count, uint8_t *out) {
    if (!c || !out || count < 1) return S7_ERR_ARGUMENT;
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    size_t item = s7_ppi_item_size(area);
    if (item == 0) return S7_ERR_ARGUMENT;
    if ((size_t)count * item > (size_t)c->pdu_length - 18) return S7_ERR_RANGE;
    uint16_t ref = next_reference(c);
    s7_bytes request, reply;
    s7_response response;
    S7_TRY(s7_ppi_read_request(ref, area, start, count, c->pdu_length, &request));
    S7_TRY(exchange(c, &request, &reply, &response));
    const uint8_t *payload;
    size_t size;
    uint8_t code;
    /* python-snap7 checks a reply by its byte size only, so a 16-bit word decodes like WORD. */
    s7_status st = s7_decode_read_wl(&response, ref, reply_length(area), count, &payload, &size, &code);
    if (st == S7_OK) memcpy(out, payload, size);
    s7_bytes_free(&reply);
    return st == S7_ERR_MALFORMED || st == S7_ERR_TRUNCATED ? S7_ERR_PROTOCOL : st;
}

s7_status s7_ppi_client_write_area(s7_ppi_client *c, s7_ppi_area area, uint32_t start, const uint8_t *data,
                                   size_t size) {
    if (!c || !data) return S7_ERR_ARGUMENT;
    if (!c->connected) return S7_ERR_NOT_CONNECTED;
    size_t item = s7_ppi_item_size(area);
    if (item == 0 || size == 0 || size % item) return S7_ERR_ARGUMENT;
    if (size > (size_t)c->pdu_length - 35) return S7_ERR_RANGE;
    uint16_t ref = next_reference(c);
    s7_bytes request, reply;
    s7_response response;
    S7_TRY(s7_ppi_write_request(ref, area, start, data, size, c->pdu_length, &request));
    S7_TRY(exchange(c, &request, &reply, &response));
    uint8_t code = 0xff;
    s7_status st = s7_decode_write(&response, ref, &code);
    s7_bytes_free(&reply);
    return st == S7_ERR_MALFORMED || st == S7_ERR_TRUNCATED ? S7_ERR_PROTOCOL : st;
}

s7_status s7_ppi_client_v_read(s7_ppi_client *c, uint32_t start, uint8_t *out, size_t size) {
    if (size > UINT32_MAX) return S7_ERR_RANGE;
    return s7_ppi_client_read_area(c, S7_PPI_AREA_V, start, (uint32_t)size, out);
}

s7_status s7_ppi_client_v_write(s7_ppi_client *c, uint32_t start, const uint8_t *data, size_t size) {
    return s7_ppi_client_write_area(c, S7_PPI_AREA_V, start, data, size);
}
