#include "s7/logo_client.h"

#include <string.h>

#include "buffer.h"

s7_status s7_logo_connect(s7_client *client, const char *host, uint16_t local_tsap, uint16_t logo_tsap, uint16_t port,
                          int timeout_ms) {
    if (!client || !host || logo_tsap == 0) return S7_ERR_ARGUMENT;
    s7_connect_options o;
    s7_connect_options_init(&o);
    o.host = host;
    o.port = port;
    o.local_tsap = local_tsap;
    o.remote_tsap = logo_tsap;
    if (timeout_ms > 0) o.timeout_ms = timeout_ms;
    return s7_client_connect(client, &o);
}

static s7_status parse(const char *text, s7_logo_address *address) {
    if (!text) return S7_ERR_ARGUMENT;
    return s7_logo_parse(text, strlen(text), address);
}

s7_status s7_logo_read(s7_client *client, const char *text, int32_t *value) {
    if (!client || !value) return S7_ERR_ARGUMENT;
    s7_logo_address address;
    S7_TRY(parse(text, &address));
    uint32_t offset;
    size_t size;
    s7_logo_access(&address, &offset, &size);
    uint8_t data[4];
    S7_TRY(s7_client_db_read(client, 1, offset, data, size));
    return s7_logo_decode(&address, data, size, value);
}

s7_status s7_logo_write(s7_client *client, const char *text, int64_t value) {
    if (!client) return S7_ERR_ARGUMENT;
    s7_logo_address address;
    S7_TRY(parse(text, &address));
    uint32_t offset;
    size_t size;
    s7_logo_access(&address, &offset, &size);
    uint8_t current = 0, data[4];
    if (address.kind == S7_LOGO_BIT) S7_TRY(s7_client_db_read(client, 1, offset, &current, 1));
    S7_TRY(s7_logo_encode(&address, value, current, data, &size));
    return s7_client_db_write(client, 1, offset, data, size);
}
