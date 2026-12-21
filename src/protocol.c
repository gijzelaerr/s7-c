#include "s7/protocol.h"

#include <string.h>

#include "buffer.h"

#define PROTOCOL_ID 0x32
#define JOB_HEADER 10
#define RESPONSE_HEADER 12

bool s7_block_type_valid(unsigned code) { return code == 0x38 || (code >= 0x41 && code <= 0x46); }

bool s7_area_valid(unsigned area) {
    return area == S7_AREA_PE || area == S7_AREA_PA || area == S7_AREA_MK || area == S7_AREA_DB ||
           area == S7_AREA_CT || area == S7_AREA_TM;
}

static bool element_addressed(s7_area area) { return area == S7_AREA_CT || area == S7_AREA_TM; }

size_t s7_area_element_size(s7_area area) { return element_addressed(area) ? 2 : 1; }

static uint8_t data_transport_size(s7_area area) { return element_addressed(area) ? S7_TS_OCTET : S7_TS_BYTE; }

static uint8_t word_length(s7_area area) {
    if (area == S7_AREA_CT) return 0x1c;
    if (area == S7_AREA_TM) return 0x1d;
    return 0x02;
}

/* --- headers ---------------------------------------------------------------------------- */

static s7_status encode_with_header(uint8_t pdu_type, uint16_t reference, const uint8_t *parameters,
                                    size_t parameters_size, const uint8_t *data, size_t data_size, int error_word,
                                    s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (parameters_size > S7_MAX_SECTION || data_size > S7_MAX_SECTION) return S7_ERR_RANGE;
    s7_buf buf;
    s7_buf_init(&buf);
    s7_buf_u8(&buf, PROTOCOL_ID);
    s7_buf_u8(&buf, pdu_type);
    s7_buf_u16(&buf, 0);
    s7_buf_u16(&buf, reference);
    s7_buf_u16(&buf, (uint16_t)parameters_size);
    s7_buf_u16(&buf, (uint16_t)data_size);
    if (error_word) s7_buf_u16(&buf, 0);
    s7_buf_append(&buf, parameters, parameters_size);
    s7_buf_append(&buf, data, data_size);
    return s7_buf_take(&buf, out);
}

s7_status s7_encode_job(uint16_t reference, const uint8_t *parameters, size_t parameters_size, const uint8_t *data,
                        size_t data_size, s7_bytes *out) {
    return encode_with_header(S7_PDU_JOB, reference, parameters, parameters_size, data, data_size, 0, out);
}

s7_status s7_encode_ack_data(uint16_t reference, const uint8_t *parameters, size_t parameters_size,
                             const uint8_t *data, size_t data_size, s7_bytes *out) {
    return encode_with_header(S7_PDU_ACK_DATA, reference, parameters, parameters_size, data, data_size, 1, out);
}

s7_status s7_encode_userdata(uint16_t reference, const uint8_t *parameters, size_t parameters_size,
                             const uint8_t *data, size_t data_size, s7_bytes *out) {
    return encode_with_header(S7_PDU_USERDATA, reference, parameters, parameters_size, data, data_size, 0, out);
}

static s7_status decode_job_typed(const uint8_t *pdu, size_t size, uint8_t pdu_type, s7_job *job) {
    if (size < JOB_HEADER) return S7_ERR_TRUNCATED;
    if (pdu[0] != PROTOCOL_ID || pdu[1] != pdu_type) return S7_ERR_MALFORMED;
    uint16_t parameters_size = s7_get_u16(pdu + 6), data_size = s7_get_u16(pdu + 8);
    if ((size_t)JOB_HEADER + parameters_size + data_size != size) return S7_ERR_MALFORMED;
    job->reference = s7_get_u16(pdu + 4);
    job->parameters = pdu + JOB_HEADER;
    job->parameters_size = parameters_size;
    job->data = pdu + JOB_HEADER + parameters_size;
    job->data_size = data_size;
    return S7_OK;
}

s7_status s7_decode_job(const uint8_t *pdu, size_t size, s7_job *job) {
    if (size >= 2 && pdu[0] == PROTOCOL_ID && pdu[1] != S7_PDU_JOB) return S7_ERR_MALFORMED;
    return decode_job_typed(pdu, size, S7_PDU_JOB, job);
}

s7_status s7_decode_userdata_request(const uint8_t *pdu, size_t size, s7_job *job) {
    if (size < 2) return S7_ERR_TRUNCATED;
    if (pdu[1] != S7_PDU_USERDATA) return S7_ERR_MALFORMED;
    return decode_job_typed(pdu, size, S7_PDU_USERDATA, job);
}

s7_status s7_decode_response(const uint8_t *pdu, size_t size, s7_response *response) {
    if (size >= 1 && pdu[0] != PROTOCOL_ID) return S7_ERR_MALFORMED;
    if (size >= 2 && pdu[1] != S7_PDU_ACK && pdu[1] != S7_PDU_ACK_DATA) return S7_ERR_MALFORMED;
    if (size < RESPONSE_HEADER) return S7_ERR_TRUNCATED;
    uint16_t parameters_size = s7_get_u16(pdu + 6), data_size = s7_get_u16(pdu + 8);
    if ((size_t)RESPONSE_HEADER + parameters_size + data_size != size) return S7_ERR_MALFORMED;
    response->pdu_type = pdu[1];
    response->reference = s7_get_u16(pdu + 4);
    response->error_class = pdu[10];
    response->error_code = pdu[11];
    response->parameters = pdu + RESPONSE_HEADER;
    response->parameters_size = parameters_size;
    response->data = pdu + RESPONSE_HEADER + parameters_size;
    response->data_size = data_size;
    return S7_OK;
}

static s7_status validate(const s7_response *response, uint16_t reference, uint8_t function, bool any_ack) {
    if (response->reference != reference) return S7_ERR_PROTOCOL;
    if (response->error_class != 0 || response->error_code != 0) return S7_ERR_PLC;
    if (!any_ack && response->pdu_type != S7_PDU_ACK_DATA) return S7_ERR_PROTOCOL;
    if (response->parameters_size < 1) return S7_ERR_TRUNCATED;
    if (response->parameters[0] != function) return S7_ERR_PROTOCOL;
    return S7_OK;
}

s7_status s7_validate_response(const s7_response *response, uint16_t reference, uint8_t function) {
    return validate(response, reference, function, false);
}

s7_status s7_validate_acknowledgement(const s7_response *response, uint16_t reference, uint8_t function) {
    return validate(response, reference, function, true);
}

s7_status s7_pdu_reference(const uint8_t *pdu, size_t size, uint16_t *reference) {
    if (size >= 1 && pdu[0] != PROTOCOL_ID) return S7_ERR_MALFORMED;
    if (size < 6) return S7_ERR_TRUNCATED;
    *reference = s7_get_u16(pdu + 4);
    return S7_OK;
}

/* --- setup ------------------------------------------------------------------------------ */

s7_status s7_encode_setup_communication(uint16_t reference, const s7_setup *setup, s7_bytes *out) {
    uint8_t parameters[8] = {S7_FUNC_SETUP_COMMUNICATION, 0};
    s7_put_u16(parameters + 2, setup->max_amq_caller);
    s7_put_u16(parameters + 4, setup->max_amq_callee);
    s7_put_u16(parameters + 6, setup->pdu_length);
    return s7_encode_job(reference, parameters, sizeof parameters, NULL, 0, out);
}

s7_status s7_decode_setup_communication(const s7_response *response, uint16_t reference, s7_setup *setup) {
    S7_TRY(s7_validate_response(response, reference, S7_FUNC_SETUP_COMMUNICATION));
    if (response->parameters_size != 8) return S7_ERR_MALFORMED;
    setup->max_amq_caller = s7_get_u16(response->parameters + 2);
    setup->max_amq_callee = s7_get_u16(response->parameters + 4);
    setup->pdu_length = s7_get_u16(response->parameters + 6);
    if (setup->pdu_length < 240) return S7_ERR_PROTOCOL;
    return S7_OK;
}

/* --- read and write ---------------------------------------------------------------------- */

s7_status s7_encode_item_address(const s7_range *range, uint8_t out[12]) {
    if (!s7_area_valid(range->area)) return S7_ERR_ARGUMENT;
    if (range->count == 0 || range->count > S7_MAX_SECTION) return S7_ERR_RANGE;
    if (range->area != S7_AREA_DB && range->db_number != 0) return S7_ERR_ARGUMENT;
    uint64_t address, last;
    if (element_addressed(range->area)) {
        address = range->start;
        last = (uint64_t)range->start + range->count - 1;
    } else {
        address = (uint64_t)range->start * 8;
        last = ((uint64_t)range->start + range->count - 1) * 8;
    }
    if (address > 0xffffff || last > 0xffffff) return S7_ERR_RANGE;
    out[0] = 0x12;
    out[1] = 0x0a;
    out[2] = 0x10;
    out[3] = word_length(range->area);
    s7_put_u16(out + 4, (uint16_t)range->count);
    s7_put_u16(out + 6, range->area == S7_AREA_DB ? range->db_number : 0);
    out[8] = (uint8_t)range->area;
    out[9] = (uint8_t)(address >> 16);
    out[10] = (uint8_t)(address >> 8);
    out[11] = (uint8_t)address;
    return S7_OK;
}

s7_status s7_encode_read_many(uint16_t reference, const s7_range *ranges, size_t count, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (count == 0 || count > S7_MAX_ITEMS) return S7_ERR_ARGUMENT;
    uint8_t parameters[2 + 12 * S7_MAX_ITEMS];
    parameters[0] = S7_FUNC_READ;
    parameters[1] = (uint8_t)count;
    for (size_t i = 0; i < count; i++) S7_TRY(s7_encode_item_address(&ranges[i], parameters + 2 + 12 * i));
    return s7_encode_job(reference, parameters, 2 + 12 * count, NULL, 0, out);
}

s7_status s7_encode_read(uint16_t reference, const s7_range *range, s7_bytes *out) {
    return s7_encode_read_many(reference, range, 1, out);
}

s7_status s7_encode_db_read(uint16_t reference, uint16_t db_number, uint32_t start, uint32_t size, s7_bytes *out) {
    s7_range range = {S7_AREA_DB, db_number, start, size};
    return s7_encode_read(reference, &range, out);
}

s7_status s7_encode_write_many(uint16_t reference, const s7_write_item *items, size_t count, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (count == 0 || count > S7_MAX_ITEMS) return S7_ERR_ARGUMENT;
    uint8_t parameters[2 + 12 * S7_MAX_ITEMS];
    parameters[0] = S7_FUNC_WRITE;
    parameters[1] = (uint8_t)count;
    s7_buf data;
    s7_buf_init(&data);
    s7_status status = S7_OK;
    for (size_t i = 0; i < count && status == S7_OK; i++) {
        const s7_write_item *item = &items[i];
        status = s7_encode_item_address(&item->range, parameters + 2 + 12 * i);
        if (status != S7_OK) break;
        if (item->size != (size_t)item->range.count * s7_area_element_size(item->range.area)) {
            status = S7_ERR_ARGUMENT;
            break;
        }
        uint8_t transport = data_transport_size(item->range.area);
        size_t length = transport == S7_TS_OCTET ? item->size : item->size * 8;
        if (length > S7_MAX_SECTION) {
            status = S7_ERR_RANGE;
            break;
        }
        s7_buf_u8(&data, 0);
        s7_buf_u8(&data, transport);
        s7_buf_u16(&data, (uint16_t)length);
        s7_buf_append(&data, item->payload, item->size);
        if (i + 1 < count && item->size % 2 != 0) s7_buf_u8(&data, 0);
    }
    if (status == S7_OK && data.failed) status = S7_ERR_NO_MEMORY;
    if (status == S7_OK) status = s7_encode_job(reference, parameters, 2 + 12 * count, data.data, data.size, out);
    s7_buf_free(&data);
    return status;
}

s7_status s7_encode_write(uint16_t reference, const s7_range *range, const uint8_t *payload, size_t size,
                          s7_bytes *out) {
    s7_write_item item = {*range, payload, size};
    return s7_encode_write_many(reference, &item, 1, out);
}

static s7_status payload_size(uint8_t transport, uint16_t length, size_t *size) {
    if (transport == S7_TS_OCTET) {
        *size = length;
        return S7_OK;
    }
    if (length % 8 != 0) return S7_ERR_MALFORMED;
    *size = length / 8u;
    return S7_OK;
}

static bool transport_fits(s7_area area, uint8_t transport) {
    return transport == data_transport_size(area) || (element_addressed(area) && transport == S7_TS_BYTE);
}

static s7_status item_parameters(const s7_response *response, uint16_t reference, uint8_t function, size_t count) {
    S7_TRY(s7_validate_response(response, reference, function));
    if (response->parameters_size != 2) return S7_ERR_MALFORMED;
    if (response->parameters[1] != count) return S7_ERR_MALFORMED;
    return S7_OK;
}

s7_status s7_decode_read(const s7_response *response, uint16_t reference, s7_area area, size_t expected_size,
                         const uint8_t **payload) {
    S7_TRY(item_parameters(response, reference, S7_FUNC_READ, 1));
    if (response->data_size < 4) return S7_ERR_TRUNCATED;
    const uint8_t *d = response->data;
    if (d[0] != 0xff) return S7_ERR_PLC;
    if (!transport_fits(area, d[1])) return S7_ERR_MALFORMED;
    size_t size;
    S7_TRY(payload_size(d[1], s7_get_u16(d + 2), &size));
    if (size != expected_size) return S7_ERR_MALFORMED;
    if (response->data_size != 4 + size) return 4 + size > response->data_size ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
    *payload = d + 4;
    return S7_OK;
}

s7_status s7_decode_read_many(const s7_response *response, uint16_t reference, const s7_range *ranges, size_t count,
                              s7_read_result *results) {
    if (count == 0 || count > S7_MAX_ITEMS) return S7_ERR_ARGUMENT;
    S7_TRY(item_parameters(response, reference, S7_FUNC_READ, count));
    s7_reader reader = s7_reader_make(response->data, response->data_size);
    for (size_t i = 0; i < count; i++) {
        uint8_t code, transport;
        uint16_t length;
        const uint8_t *bytes;
        size_t size;
        S7_TRY(s7_read_u8(&reader, &code));
        S7_TRY(s7_read_u8(&reader, &transport));
        S7_TRY(s7_read_u16(&reader, &length));
        S7_TRY(payload_size(transport, length, &size));
        S7_TRY(s7_read_bytes(&reader, size, &bytes));
        if (i + 1 < count && size % 2 != 0) {
            uint8_t padding;
            S7_TRY(s7_read_u8(&reader, &padding));
        }
        results[i].return_code = code;
        results[i].data = NULL;
        results[i].size = 0;
        if (code == 0xff) {
            if (!transport_fits(ranges[i].area, transport)) return S7_ERR_MALFORMED;
            if (size != (size_t)ranges[i].count * s7_area_element_size(ranges[i].area)) return S7_ERR_MALFORMED;
            results[i].data = bytes;
            results[i].size = size;
        }
    }
    return s7_read_finish(&reader);
}

s7_status s7_decode_write_many(const s7_response *response, uint16_t reference, size_t count, uint8_t *codes) {
    if (count == 0 || count > S7_MAX_ITEMS) return S7_ERR_ARGUMENT;
    S7_TRY(item_parameters(response, reference, S7_FUNC_WRITE, count));
    if (response->data_size < count) return S7_ERR_TRUNCATED;
    if (response->data_size > count) return S7_ERR_MALFORMED;
    memcpy(codes, response->data, count);
    return S7_OK;
}

s7_status s7_decode_write(const s7_response *response, uint16_t reference, uint8_t *code) {
    S7_TRY(item_parameters(response, reference, S7_FUNC_WRITE, 1));
    if (response->data_size != 1) return S7_ERR_MALFORMED;
    *code = response->data[0];
    return *code == 0xff ? S7_OK : S7_ERR_PLC;
}

/* --- USER_DATA ---------------------------------------------------------------------------- */

static size_t userdata_parameters(uint8_t group, uint8_t subfunction, uint8_t sequence, bool continuation,
                                  uint8_t out[12]) {
    out[0] = 0;
    out[1] = 1;
    out[2] = 0x12;
    if (continuation) {
        out[3] = 0x08;
        out[4] = 0x12;
        out[5] = (uint8_t)(0x40 | group);
        out[6] = subfunction;
        out[7] = sequence;
        out[8] = out[9] = out[10] = out[11] = 0;
        return 12;
    }
    out[3] = 0x04;
    out[4] = 0x11;
    out[5] = (uint8_t)(0x40 | group);
    out[6] = subfunction;
    out[7] = sequence;
    return 8;
}

static const uint8_t null_data[4] = {0x0a, 0, 0, 0};

static s7_status userdata_request(uint16_t reference, uint8_t group, uint8_t subfunction, uint8_t sequence,
                                  bool continuation, const uint8_t *data, size_t data_size, s7_bytes *out) {
    uint8_t parameters[12];
    size_t parameters_size = userdata_parameters(group, subfunction, sequence, continuation, parameters);
    return s7_encode_userdata(reference, parameters, parameters_size, data, data_size, out);
}

static s7_status userdata_item(uint16_t reference, uint8_t group, uint8_t subfunction, const uint8_t *payload,
                               size_t size, s7_bytes *out) {
    uint8_t data[4 + 16];
    data[0] = 0xff;
    data[1] = S7_TS_OCTET;
    s7_put_u16(data + 2, (uint16_t)size);
    memcpy(data + 4, payload, size);
    return userdata_request(reference, group, subfunction, 0, false, data, 4 + size, out);
}

s7_status s7_encode_read_szl(uint16_t reference, uint16_t id, uint16_t index, s7_bytes *out) {
    uint8_t payload[4];
    s7_put_u16(payload, id);
    s7_put_u16(payload + 2, index);
    return userdata_item(reference, S7_GROUP_SZL, S7_SUB_READ_SZL, payload, 4, out);
}

s7_status s7_encode_userdata_next(uint16_t reference, uint8_t group, uint8_t subfunction, uint8_t sequence,
                                  s7_bytes *out) {
    return userdata_request(reference, group, subfunction, sequence, true, null_data, 4, out);
}

s7_status s7_encode_read_szl_next(uint16_t reference, uint8_t sequence, s7_bytes *out) {
    return s7_encode_userdata_next(reference, S7_GROUP_SZL, S7_SUB_READ_SZL, sequence, out);
}

s7_status s7_encode_read_clock(uint16_t reference, s7_bytes *out) {
    return userdata_request(reference, S7_GROUP_CLOCK, S7_SUB_READ_CLOCK, 0, false, null_data, 4, out);
}

s7_status s7_encode_set_clock(uint16_t reference, const uint8_t payload[10], s7_bytes *out) {
    return userdata_item(reference, S7_GROUP_CLOCK, S7_SUB_SET_CLOCK, payload, 10, out);
}

s7_status s7_encode_set_password(uint16_t reference, const uint8_t encoded[8], s7_bytes *out) {
    return userdata_item(reference, S7_GROUP_SECURITY, S7_SUB_SET_PASSWORD, encoded, 8, out);
}

s7_status s7_encode_clear_password(uint16_t reference, s7_bytes *out) {
    return userdata_request(reference, S7_GROUP_SECURITY, S7_SUB_CLEAR_PASSWORD, 0, false, null_data, 4, out);
}

s7_status s7_encode_list_blocks(uint16_t reference, s7_bytes *out) {
    return userdata_request(reference, S7_GROUP_BLOCKS, S7_SUB_LIST_BLOCKS, 0, false, null_data, 4, out);
}

s7_status s7_encode_list_blocks_of_type(uint16_t reference, unsigned block_type, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (!s7_block_type_valid(block_type)) return S7_ERR_ARGUMENT;
    uint8_t payload[2] = {0x30, (uint8_t)block_type};
    return userdata_item(reference, S7_GROUP_BLOCKS, S7_SUB_LIST_BLOCKS_OF_TYPE, payload, 2, out);
}

static s7_status decimal(uint32_t value, unsigned digits, uint8_t *out) {
    uint32_t limit = 1;
    for (unsigned i = 0; i < digits; i++) limit *= 10;
    if (value >= limit) return S7_ERR_RANGE;
    for (unsigned i = digits; i-- > 0;) {
        out[i] = (uint8_t)('0' + value % 10);
        value /= 10;
    }
    return S7_OK;
}

s7_status s7_encode_block_info(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (!s7_block_type_valid(block_type)) return S7_ERR_ARGUMENT;
    uint8_t payload[8] = {0x30, (uint8_t)block_type};
    S7_TRY(decimal(number, 5, payload + 2));
    payload[7] = 0x41;
    return userdata_item(reference, S7_GROUP_BLOCKS, S7_SUB_BLOCK_INFO, payload, 8, out);
}

static bool null_acknowledgement_allowed(uint8_t group, uint8_t subfunction) {
    return (group == S7_GROUP_CLOCK && subfunction == S7_SUB_SET_CLOCK) ||
           (group == S7_GROUP_SECURITY &&
            (subfunction == S7_SUB_SET_PASSWORD || subfunction == S7_SUB_CLEAR_PASSWORD));
}

/* A reply of another group is a PLC refusal only when it is a complete refusal without
 * data (see LeanS7/Management.lean, userDataGroupMismatchError). */
static s7_status group_mismatch(uint8_t type_group, const uint8_t *parameters, const uint8_t *data,
                                size_t data_size, s7_userdata_response *response) {
    uint8_t last = parameters[9];
    uint16_t error = s7_get_u16(parameters + 10);
    if (data_size != 4) return S7_ERR_MALFORMED;
    uint8_t code = data[0];
    uint16_t length = s7_get_u16(data + 2);
    if ((type_group & 0xf0) == 0x80 && last == 0 && error != 0 && code != 0xff && length == 0) {
        response->error = error;
        response->return_code = code;
        return S7_ERR_PLC;
    }
    return S7_ERR_MALFORMED;
}

s7_status s7_decode_userdata_response(const uint8_t *pdu, size_t size, uint16_t reference, uint8_t group,
                                      uint8_t subfunction, s7_userdata_response *response) {
    memset(response, 0, sizeof *response);
    if (size >= 1 && pdu[0] != PROTOCOL_ID) return S7_ERR_MALFORMED;
    if (size >= 2 && pdu[1] != S7_PDU_USERDATA) return S7_ERR_MALFORMED;
    if (size < 6) return S7_ERR_TRUNCATED;
    if (s7_get_u16(pdu + 4) != reference) return S7_ERR_PROTOCOL;
    if (size < JOB_HEADER) return S7_ERR_TRUNCATED;
    uint16_t parameters_size = s7_get_u16(pdu + 6), data_size = s7_get_u16(pdu + 8);
    if ((size_t)JOB_HEADER + parameters_size + data_size != size) return S7_ERR_MALFORMED;
    if (parameters_size != 12) return S7_ERR_MALFORMED;
    const uint8_t *p = pdu + JOB_HEADER, *data = p + 12;
    if (p[0] != 0 || p[1] != 1 || p[2] != 0x12) return S7_ERR_MALFORMED;
    if (p[3] != 8 || p[4] != 0x12) return S7_ERR_MALFORMED;
    uint8_t type_group = p[5];
    if ((type_group & 0xf0) != 0x80 || (type_group & 0x0f) != group)
        return group_mismatch(type_group, p, data, data_size, response);
    if (p[6] != subfunction) return S7_ERR_MALFORMED;
    response->reference = reference;
    response->group = group;
    response->subfunction = subfunction;
    response->sequence = p[7];
    response->data_unit_reference = p[8];
    if (p[9] != 0 && p[9] != 1) return S7_ERR_MALFORMED;
    response->more = p[9] != 0;
    response->error = s7_get_u16(p + 10);
    if (response->error != 0) return S7_ERR_PLC;
    if (data_size < 4) return S7_ERR_TRUNCATED;
    response->return_code = data[0];
    response->transport_size = data[1];
    uint16_t length = s7_get_u16(data + 2);
    bool null_ack = data[0] == 0x0a && null_acknowledgement_allowed(group, subfunction);
    if (data[0] != 0xff && !null_ack) return S7_ERR_PLC;
    if (null_ack) {
        if (data[1] != 0 || length != 0 || p[9] != 0) return S7_ERR_MALFORMED;
    } else if (data[1] != S7_TS_OCTET) {
        return S7_ERR_MALFORMED;
    }
    if ((size_t)4 + length > data_size) return S7_ERR_TRUNCATED;
    if ((size_t)4 + length < data_size) return S7_ERR_MALFORMED;
    response->payload = data + 4;
    response->payload_size = length;
    return S7_OK;
}

s7_status s7_encode_password(const char *password, uint8_t out[8]) {
    size_t length = password != NULL ? strlen(password) : 0;
    if (length == 0 || length > 8) return S7_ERR_ARGUMENT;
    uint8_t raw[8];
    memset(raw, 0x20, sizeof raw);
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)password[i];
        if (c > 0x7f) return S7_ERR_ARGUMENT;
        raw[i] = c;
    }
    for (size_t i = 0; i < 8; i++) out[i] = (uint8_t)(raw[i] ^ 0x55 ^ (i < 2 ? 0 : out[i - 2]));
    return S7_OK;
}

s7_status s7_decode_szl(uint16_t id, uint16_t index, const uint8_t *payload, size_t size, s7_szl *szl) {
    if (size < 4) return S7_ERR_TRUNCATED;
    szl->id = id;
    szl->index = index;
    szl->record_length = s7_get_u16(payload);
    szl->record_count = s7_get_u16(payload + 2);
    szl->data = payload + 4;
    szl->size = size - 4;
    if ((size_t)szl->record_length * szl->record_count != szl->size) return S7_ERR_MALFORMED;
    return S7_OK;
}

/* --- clock -------------------------------------------------------------------------------- */

static bool leap(int year) { return year % 400 == 0 || (year % 4 == 0 && year % 100 != 0); }

static int days_in_month(int year, int month) {
    static const int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    return month == 2 && leap(year) ? 29 : days[month - 1];
}

static s7_status validate_datetime(const s7_datetime *v) {
    if (v->year < 1990 || v->year > 2089) return S7_ERR_RANGE;
    if (v->month < 1 || v->month > 12) return S7_ERR_RANGE;
    if (v->day < 1 || v->day > days_in_month(v->year, v->month)) return S7_ERR_RANGE;
    if (v->hour < 0 || v->hour > 23 || v->minute < 0 || v->minute > 59 || v->second < 0 || v->second > 59)
        return S7_ERR_RANGE;
    if (v->millisecond < 0 || v->millisecond > 999) return S7_ERR_RANGE;
    if (v->weekday < 1 || v->weekday > 7) return S7_ERR_RANGE;
    return S7_OK;
}

static uint8_t bcd(int value) { return (uint8_t)((value / 10) * 16 + value % 10); }

static s7_status unbcd(uint8_t value, int *out) {
    if (value / 16 > 9 || value % 16 > 9) return S7_ERR_MALFORMED;
    *out = value / 16 * 10 + value % 16;
    return S7_OK;
}

s7_status s7_encode_plc_datetime(const s7_datetime *value, uint8_t out[10]) {
    S7_TRY(validate_datetime(value));
    out[0] = 0;
    out[1] = 0x19;
    out[2] = bcd(value->year % 100);
    out[3] = bcd(value->month);
    out[4] = bcd(value->day);
    out[5] = bcd(value->hour);
    out[6] = bcd(value->minute);
    out[7] = bcd(value->second);
    out[8] = bcd(value->millisecond / 10);
    out[9] = (uint8_t)((value->millisecond % 10) * 16 + value->weekday);
    return S7_OK;
}

s7_status s7_decode_plc_datetime(const uint8_t *payload, size_t size, s7_datetime *value) {
    if (size != 10) return size < 10 ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
    if (payload[9] / 16 > 9) return S7_ERR_MALFORMED;
    int year, ms_high;
    S7_TRY(unbcd(payload[2], &year));
    value->year = year < 90 ? 2000 + year : 1900 + year;
    S7_TRY(unbcd(payload[3], &value->month));
    S7_TRY(unbcd(payload[4], &value->day));
    S7_TRY(unbcd(payload[5], &value->hour));
    S7_TRY(unbcd(payload[6], &value->minute));
    S7_TRY(unbcd(payload[7], &value->second));
    S7_TRY(unbcd(payload[8], &ms_high));
    value->millisecond = ms_high * 10 + payload[9] / 16;
    value->weekday = payload[9] % 16;
    return validate_datetime(value) == S7_OK ? S7_OK : S7_ERR_MALFORMED;
}

/* --- PLC control ---------------------------------------------------------------------------- */

static s7_status job_with(uint16_t reference, const uint8_t *head, size_t head_size, const char *text,
                          s7_bytes *out) {
    uint8_t parameters[64];
    size_t text_size = strlen(text);
    memcpy(parameters, head, head_size);
    memcpy(parameters + head_size, text, text_size);
    return s7_encode_job(reference, parameters, head_size + text_size, NULL, 0, out);
}

s7_status s7_encode_plc_stop(uint16_t reference, s7_bytes *out) {
    static const uint8_t head[] = {S7_FUNC_PLC_STOP, 0, 0, 0, 0, 0, 9};
    return job_with(reference, head, sizeof head, "P_PROGRAM", out);
}

s7_status s7_encode_plc_hot_start(uint16_t reference, s7_bytes *out) {
    static const uint8_t head[] = {S7_FUNC_PLC_CONTROL, 0, 0, 0, 0, 0, 0, 0xfd, 0, 0, 9};
    return job_with(reference, head, sizeof head, "P_PROGRAM", out);
}

s7_status s7_encode_plc_cold_start(uint16_t reference, s7_bytes *out) {
    static const uint8_t head[] = {S7_FUNC_PLC_CONTROL, 0, 0, 0, 0, 0, 0, 0xfd, 0, 2, 0x43, 0x20, 9};
    return job_with(reference, head, sizeof head, "P_PROGRAM", out);
}

s7_status s7_encode_compress(uint16_t reference, s7_bytes *out) {
    static const uint8_t head[] = {S7_FUNC_PLC_CONTROL, 0, 0, 0, 0, 0, 0, 0xfd, 0, 0, 5};
    return job_with(reference, head, sizeof head, "_GARB", out);
}

s7_status s7_encode_copy_ram_to_rom(uint16_t reference, s7_bytes *out) {
    static const uint8_t head[] = {S7_FUNC_PLC_CONTROL, 0, 0, 0, 0, 0, 0, 0xfd, 0, 2, 0x45, 0x50, 5};
    return job_with(reference, head, sizeof head, "_MODU", out);
}

static s7_status block_service(uint16_t reference, unsigned block_type, uint32_t number, uint8_t marker,
                               const char *service, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (!s7_block_type_valid(block_type)) return S7_ERR_ARGUMENT;
    uint8_t head[23] = {S7_FUNC_PLC_CONTROL, 0, 0, 0, 0, 0, 0, 0xfd, 0, 10, 1, 0, 0x30, (uint8_t)block_type};
    S7_TRY(decimal(number, 5, head + 14));
    head[19] = marker;
    head[20] = 5;
    return job_with(reference, head, 21, service, out);
}

s7_status s7_encode_delete_block(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out) {
    return block_service(reference, block_type, number, 0x42, "_DELE", out);
}

s7_status s7_encode_insert_block(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out) {
    return block_service(reference, block_type, number, 0x50, "_INSE", out);
}

s7_status s7_decode_plc_control(const s7_response *response, uint16_t reference, uint8_t function) {
    S7_TRY(s7_validate_acknowledgement(response, reference, function));
    if (response->parameters_size != 1 && response->parameters_size != 2) return S7_ERR_MALFORMED;
    if (response->data_size != 0) return S7_ERR_MALFORMED;
    return S7_OK;
}

/* --- blocks -------------------------------------------------------------------------------- */

s7_status s7_decode_block_counts(const uint8_t *payload, size_t size, s7_block_counts *counts) {
    if (size != 28) return size < 28 ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
    memset(counts, 0, sizeof *counts);
    unsigned seen = 0;
    for (size_t i = 0; i < 7; i++) {
        const uint8_t *record = payload + 4 * i;
        if (record[0] != 0x30) return S7_ERR_MALFORMED;
        unsigned code = record[1];
        if (!s7_block_type_valid(code)) return S7_ERR_MALFORMED;
        unsigned bit = code == 0x38 ? 0 : code - 0x40;
        if (seen & (1u << bit)) return S7_ERR_MALFORMED;
        seen |= 1u << bit;
        uint16_t count = s7_get_u16(record + 2);
        switch (code) {
        case S7_BLOCK_OB: counts->ob = count; break;
        case S7_BLOCK_DB: counts->db = count; break;
        case S7_BLOCK_SDB: counts->sdb = count; break;
        case S7_BLOCK_FC: counts->fc = count; break;
        case S7_BLOCK_SFC: counts->sfc = count; break;
        case S7_BLOCK_FB: counts->fb = count; break;
        default: counts->sfb = count; break;
        }
    }
    return S7_OK;
}

s7_status s7_block_entry_count(size_t size, size_t *count) {
    if (size % 4 != 0) return S7_ERR_MALFORMED;
    *count = size / 4;
    return S7_OK;
}

s7_status s7_decode_block_entries(const uint8_t *payload, size_t size, s7_block_entry *entries) {
    size_t count;
    S7_TRY(s7_block_entry_count(size, &count));
    for (size_t i = 0; i < count; i++) {
        entries[i].number = s7_get_u16(payload + 4 * i);
        entries[i].flags = payload[4 * i + 2];
        entries[i].language = payload[4 * i + 3];
    }
    return S7_OK;
}

static void fixed_ascii(const uint8_t *field, size_t size, char *out) {
    size_t length = size;
    while (length > 0 && (field[length - 1] == 0 || field[length - 1] == 0x20)) length--;
    memcpy(out, field, length);
    out[length] = '\0';
}

s7_status s7_decode_block_info(const uint8_t *payload, size_t size, s7_block_info *info) {
    if (size != 78) return size < 78 ? S7_ERR_TRUNCATED : S7_ERR_MALFORMED;
    info->block_type = payload[1];
    info->flags = payload[9];
    info->language = payload[10];
    info->sub_block_type = payload[11];
    info->number = s7_get_u16(payload + 12);
    info->load_size = s7_get_u32(payload + 14);
    memcpy(info->code_date, payload + 22, 6);
    memcpy(info->interface_date, payload + 28, 6);
    info->sbb_size = s7_get_u16(payload + 34);
    info->local_data_size = s7_get_u16(payload + 38);
    info->mc7_size = s7_get_u16(payload + 40);
    fixed_ascii(payload + 42, 8, info->author);
    fixed_ascii(payload + 50, 8, info->family);
    fixed_ascii(payload + 58, 8, info->header);
    info->version = payload[66];
    info->checksum = s7_get_u16(payload + 68);
    return S7_OK;
}

/* Snap7's TS7CompactBlockInfo (36 bytes) and TS7BlockFooter (56 bytes), s7_types.h. */
#define COMPACT_HEADER 36u
#define BLOCK_FOOTER 56u

s7_status s7_decode_pg_block_info(const uint8_t *block, size_t size, s7_block_info *info) {
    if (!block || !info) return S7_ERR_ARGUMENT;
    if (size < COMPACT_HEADER) return S7_ERR_TRUNCATED;
    /* Snap7's CheckBlock: the load size is the block's size, and the footer follows the code */
    if (s7_get_u32(block + 8) != size) return S7_ERR_MALFORMED;
    uint16_t mc7 = s7_get_u16(block + 34);
    if ((size_t)mc7 + COMPACT_HEADER >= size || size - COMPACT_HEADER - mc7 < BLOCK_FOOTER) return S7_ERR_MALFORMED;
    memset(info, 0, sizeof *info);
    info->flags = block[3];
    info->language = block[4];
    info->block_type = block[5];
    info->sub_block_type = block[5];
    info->number = s7_get_u16(block + 6);
    info->load_size = (uint32_t)size;
    memcpy(info->code_date, block + 16, 6);
    memcpy(info->interface_date, block + 22, 6);
    info->sbb_size = s7_get_u16(block + 28);
    info->local_data_size = s7_get_u16(block + 32);
    info->mc7_size = mc7;
    const uint8_t *footer = block + size - BLOCK_FOOTER;
    fixed_ascii(footer + 20, 8, info->author);
    fixed_ascii(footer + 28, 8, info->family);
    fixed_ascii(footer + 36, 8, info->header);
    return S7_OK;
}

/* --- upload --------------------------------------------------------------------------------- */

s7_status s7_encode_start_upload(uint16_t reference, unsigned block_type, uint32_t number, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (!s7_block_type_valid(block_type)) return S7_ERR_ARGUMENT;
    uint8_t parameters[18] = {S7_FUNC_START_UPLOAD, 0, 0, 0, 0, 0, 0, 0, 9, 0x5f, 0x30, (uint8_t)block_type};
    S7_TRY(decimal(number, 5, parameters + 12));
    parameters[17] = 0x41;
    return s7_encode_job(reference, parameters, sizeof parameters, NULL, 0, out);
}

static s7_status upload_job(uint16_t reference, uint8_t function, uint8_t id, s7_bytes *out) {
    uint8_t parameters[8] = {function, 0, 0, 0, 0, 0, 0, id};
    return s7_encode_job(reference, parameters, sizeof parameters, NULL, 0, out);
}

s7_status s7_encode_upload(uint16_t reference, uint8_t upload_id, s7_bytes *out) {
    return upload_job(reference, S7_FUNC_UPLOAD, upload_id, out);
}

s7_status s7_encode_end_upload(uint16_t reference, uint8_t upload_id, s7_bytes *out) {
    return upload_job(reference, S7_FUNC_END_UPLOAD, upload_id, out);
}

s7_status s7_decode_start_upload(const s7_response *response, uint16_t reference, uint8_t *upload_id,
                                 bool *has_load_size, uint32_t *load_size) {
    S7_TRY(s7_validate_response(response, reference, S7_FUNC_START_UPLOAD));
    if (response->parameters_size != 8 && response->parameters_size != 16) return S7_ERR_MALFORMED;
    if (response->data_size != 0) return S7_ERR_MALFORMED;
    *upload_id = response->parameters[7];
    *has_load_size = false;
    *load_size = 0;
    if (response->parameters_size == 16) {
        uint32_t value = 0;
        for (size_t i = 11; i < 16; i++) {
            uint8_t c = response->parameters[i];
            if (c < '0' || c > '9') return S7_ERR_MALFORMED;
            value = value * 10 + (uint32_t)(c - '0');
        }
        *has_load_size = true;
        *load_size = value;
    }
    return S7_OK;
}

s7_status s7_decode_upload(const s7_response *response, uint16_t reference, bool *last, const uint8_t **data,
                           size_t *size) {
    S7_TRY(s7_validate_response(response, reference, S7_FUNC_UPLOAD));
    if (response->parameters_size != 2) return S7_ERR_MALFORMED;
    uint8_t more = response->parameters[1];
    if (more != 0 && more != 1) return S7_ERR_MALFORMED;
    if (response->data_size < 4) return S7_ERR_TRUNCATED;
    uint16_t length = s7_get_u16(response->data);
    if (s7_get_u16(response->data + 2) != 0x00fb) return S7_ERR_MALFORMED;
    if ((size_t)length + 4 != response->data_size) return S7_ERR_MALFORMED;
    *last = more == 0;
    *data = response->data + 4;
    *size = length;
    return S7_OK;
}

s7_status s7_decode_end_upload(const s7_response *response, uint16_t reference) {
    S7_TRY(s7_validate_response(response, reference, S7_FUNC_END_UPLOAD));
    if (response->parameters_size != 1 || response->data_size != 0) return S7_ERR_MALFORMED;
    return S7_OK;
}

/* --- download ------------------------------------------------------------------------------- */

s7_status s7_encode_request_download(uint16_t reference, unsigned block_type, uint32_t number, uint32_t load_size,
                                     uint32_t mc7_size, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (!s7_block_type_valid(block_type)) return S7_ERR_ARGUMENT;
    uint8_t parameters[33] = {S7_FUNC_REQUEST_DOWNLOAD, 0, 1, 0, 0, 0, 0, 0, 9, 0x5f, 0x30, (uint8_t)block_type};
    S7_TRY(decimal(number, 5, parameters + 12));
    parameters[17] = 0x50;
    parameters[18] = 0x0d;
    parameters[19] = 0x31;
    S7_TRY(decimal(load_size, 6, parameters + 20));
    S7_TRY(decimal(mc7_size, 6, parameters + 26));
    return s7_encode_job(reference, parameters, 32, NULL, 0, out);
}

s7_status s7_decode_request_download(const s7_response *response, uint16_t reference) {
    S7_TRY(s7_validate_response(response, reference, S7_FUNC_REQUEST_DOWNLOAD));
    if (response->parameters_size != 1 || response->data_size != 0) return S7_ERR_MALFORMED;
    return S7_OK;
}

s7_status s7_validate_download_service(const s7_job *job, uint8_t function, unsigned block_type, uint32_t number) {
    if (!s7_block_type_valid(block_type)) return S7_ERR_ARGUMENT;
    uint8_t expected[18] = {function, 0, 0, 0, 0, 0, 0, 0, 9, 0x5f, 0x30, (uint8_t)block_type};
    if (decimal(number, 5, expected + 12) != S7_OK) return S7_ERR_MALFORMED;
    expected[17] = 0x50;
    if (job->parameters_size != sizeof expected || memcmp(job->parameters, expected, sizeof expected) != 0)
        return S7_ERR_MALFORMED;
    if (job->data_size != 0) return S7_ERR_MALFORMED;
    return S7_OK;
}

s7_status s7_encode_download_fragment(uint16_t reference, bool last, const uint8_t *payload, size_t size,
                                      s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (size + 4 > S7_MAX_SECTION) return S7_ERR_RANGE;
    uint8_t parameters[2] = {S7_FUNC_DOWNLOAD, last ? 0 : 1};
    s7_buf data;
    s7_buf_init(&data);
    s7_buf_u16(&data, (uint16_t)size);
    s7_buf_u8(&data, 0);
    s7_buf_u8(&data, 0xfb);
    s7_buf_append(&data, payload, size);
    s7_status status = data.failed ? S7_ERR_NO_MEMORY
                                   : s7_encode_ack_data(reference, parameters, 2, data.data, data.size, out);
    s7_buf_free(&data);
    return status;
}

s7_status s7_encode_download_ended(uint16_t reference, s7_bytes *out) {
    uint8_t parameters[1] = {S7_FUNC_DOWNLOAD_ENDED};
    return s7_encode_ack_data(reference, parameters, 1, NULL, 0, out);
}

/* --- reads and writes with a word length -------------------------------------------------- */

size_t s7_word_length_size(s7_word_length wl) {
    switch (wl) {
    case S7_WL_BIT:
    case S7_WL_BYTE:
    case S7_WL_CHAR: return 1;
    case S7_WL_WORD:
    case S7_WL_INT:
    case S7_WL_COUNTER:
    case S7_WL_TIMER: return 2;
    case S7_WL_DWORD:
    case S7_WL_DINT:
    case S7_WL_REAL: return 4;
    }
    return 0;
}

s7_word_length s7_area_word_length(s7_area area) {
    return area == S7_AREA_TM ? S7_WL_TIMER : area == S7_AREA_CT ? S7_WL_COUNTER : S7_WL_BYTE;
}

static bool wl_element_addressed(s7_word_length wl) {
    return wl == S7_WL_BIT || wl == S7_WL_COUNTER || wl == S7_WL_TIMER;
}

s7_status s7_check_address_range(uint32_t start, s7_word_length wl, uint64_t count) {
    size_t width = s7_word_length_size(wl);
    if (width == 0) return S7_ERR_ARGUMENT;
    uint64_t n = count ? count : 1;
    if (wl_element_addressed(wl)) return (uint64_t)start + n - 1 <= 0xFFFFFF ? S7_OK : S7_ERR_RANGE;
    return (uint64_t)start + n * width - 1 <= 0xFFFFFF / 8 ? S7_OK : S7_ERR_RANGE;
}

static s7_status wl_address(s7_area area, uint16_t db, uint32_t start, s7_word_length wl, uint64_t count,
                            uint8_t out[12]) {
    if (!s7_area_valid(area)) return S7_ERR_ARGUMENT;
    if (count > 0xFFFF) return S7_ERR_RANGE;
    S7_TRY(s7_check_address_range(start, wl, count));
    uint32_t address = wl_element_addressed(wl) ? start : start * 8;
    out[0] = 0x12;
    out[1] = 0x0a;
    out[2] = 0x10;
    out[3] = (uint8_t)wl;
    s7_put_u16(out + 4, (uint16_t)count);
    s7_put_u16(out + 6, area == S7_AREA_DB ? db : 0);
    out[8] = (uint8_t)area;
    out[9] = (uint8_t)(address >> 16);
    out[10] = (uint8_t)(address >> 8);
    out[11] = (uint8_t)address;
    return S7_OK;
}

s7_status s7_encode_read_wl(uint16_t reference, s7_area area, uint16_t db_number, uint32_t start, s7_word_length wl,
                            uint32_t count, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    uint8_t parameters[14] = {S7_FUNC_READ, 1};
    S7_TRY(wl_address(area, db_number, start, wl, count, parameters + 2));
    return s7_encode_job(reference, parameters, 14, NULL, 0, out);
}

static uint8_t wl_transport(s7_word_length wl) {
    switch (wl) {
    case S7_WL_BIT: return S7_TS_BIT;
    case S7_WL_CHAR:
    case S7_WL_COUNTER:
    case S7_WL_TIMER: return S7_TS_OCTET;
    case S7_WL_INT:
    case S7_WL_DINT: return S7_TS_INT;
    case S7_WL_REAL: return S7_TS_REAL;
    default: return S7_TS_BYTE;
    }
}

s7_status s7_encode_write_wl(uint16_t reference, s7_area area, uint16_t db_number, uint32_t start, s7_word_length wl,
                             const uint8_t *data, size_t size, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    size_t width = s7_word_length_size(wl);
    if (width == 0 || size % width != 0 || (size && !data)) return S7_ERR_ARGUMENT;
    uint8_t parameters[14] = {S7_FUNC_WRITE, 1};
    S7_TRY(wl_address(area, db_number, start, wl, size / width, parameters + 2));
    uint8_t transport = wl_transport(wl);
    uint64_t length = (transport == S7_TS_BIT || transport == S7_TS_REAL || transport == S7_TS_OCTET) ? size : (uint64_t)size * 8;
    if (length > 0xFFFF || size + 4 > S7_MAX_SECTION) return S7_ERR_RANGE;
    s7_buf section;
    s7_buf_init(&section);
    s7_buf_u8(&section, 0);
    s7_buf_u8(&section, transport);
    s7_buf_u16(&section, (uint16_t)length);
    s7_buf_append(&section, data, size);
    s7_status status = section.failed ? S7_ERR_NO_MEMORY
                                      : s7_encode_job(reference, parameters, 14, section.data, section.size, out);
    s7_buf_free(&section);
    return status;
}

s7_status s7_decode_read_wl(const s7_response *response, uint16_t reference, s7_word_length wl, uint32_t count,
                            const uint8_t **payload, size_t *size, uint8_t *item_code) {
    if (item_code) *item_code = 0xff;
    S7_TRY(item_parameters(response, reference, S7_FUNC_READ, 1));
    if (response->data_size < 4) return S7_ERR_TRUNCATED;
    const uint8_t *d = response->data;
    if (d[0] != 0xff) {
        if (item_code) *item_code = d[0];
        return S7_ERR_PLC;
    }
    size_t width = s7_word_length_size(wl);
    if (width == 0) return S7_ERR_ARGUMENT;
    uint64_t expected = (uint64_t)width * count;
    if (response->data_size - 4 != expected) return S7_ERR_MALFORMED;
    uint64_t expected_length = wl == S7_WL_BIT ? count : expected;
    if (d[1] == S7_TS_BYTE || d[1] == S7_TS_INT)
        expected_length = expected * 8;
    else if (!(d[1] == S7_TS_BIT || d[1] == 0x06 || d[1] == S7_TS_REAL || d[1] == S7_TS_OCTET))
        return S7_ERR_MALFORMED;
    if (s7_get_u16(d + 2) != expected_length) return S7_ERR_MALFORMED;
    *payload = d + 4;
    *size = (size_t)expected;
    return S7_OK;
}

s7_status s7_encode_multi_read(uint16_t reference, const s7_range *ranges, size_t count, s7_bytes *out) {
    out->data = NULL;
    out->size = 0;
    if (count == 0 || count > 255) return S7_ERR_ARGUMENT;
    s7_buf p;
    s7_buf_init(&p);
    s7_buf_u8(&p, S7_FUNC_READ);
    s7_buf_u8(&p, (uint8_t)count);
    s7_status status = S7_OK;
    for (size_t i = 0; i < count && status == S7_OK; i++) {
        uint8_t spec[12];
        status = wl_address(ranges[i].area, ranges[i].db_number, ranges[i].start, S7_WL_BYTE, ranges[i].count, spec);
        s7_buf_append(&p, spec, 12);
    }
    if (status == S7_OK) status = p.failed ? S7_ERR_NO_MEMORY : s7_encode_job(reference, p.data, p.size, NULL, 0, out);
    s7_buf_free(&p);
    return status;
}

s7_status s7_decode_multi_read(const s7_response *response, uint16_t reference, size_t count, const uint8_t **data,
                               size_t *sizes, size_t *failed, uint8_t *item_code) {
    S7_TRY(item_parameters(response, reference, S7_FUNC_READ, count));
    const uint8_t *d = response->data;
    size_t n = response->data_size, at = 0;
    if (n == 0) return S7_ERR_MALFORMED;
    for (size_t i = 0; i < count; i++) {
        if (at + 4 > n) return S7_ERR_TRUNCATED;
        uint8_t code = d[at], transport = d[at + 1];
        size_t length = s7_get_u16(d + at + 2);
        at += 4;
        if (code != 0xff) {
            if (failed) *failed = i;
            if (item_code) *item_code = code;
            return S7_ERR_PLC;
        }
        size_t bytes = transport == S7_TS_BYTE ? length / 8 : length;
        if (at + bytes > n) return S7_ERR_TRUNCATED;
        data[i] = d + at;
        sizes[i] = bytes;
        at += bytes;
        if (i + 1 < count && bytes % 2) at++;
    }
    return S7_OK;
}
