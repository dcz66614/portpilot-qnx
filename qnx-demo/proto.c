#include "proto.h"

#include <string.h>

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

int pp_encode(uint16_t type, uint32_t sequence, const void *payload,
              uint16_t length, uint8_t *out, size_t out_size)
{
    if (!out || length > PP_MAX_PAYLOAD || (length > 0 && !payload))
        return -1;
    if (out_size < (size_t)PP_HEADER_SIZE + length)
        return -1;
    put_u16(out + 0, type);
    put_u16(out + 2, length);
    put_u32(out + 4, sequence);
    if (length > 0)
        memcpy(out + PP_HEADER_SIZE, payload, length);
    return PP_HEADER_SIZE + length;
}

int pp_decode(const uint8_t *frame, size_t frame_size, struct pp_header *header,
              const uint8_t **payload_out)
{
    if (!frame || !header || !payload_out)
        return -1;
    if (frame_size < PP_HEADER_SIZE)
        return -1;
    header->type = get_u16(frame + 0);
    header->length = get_u16(frame + 2);
    header->sequence = get_u32(frame + 4);
    if (header->length > PP_MAX_PAYLOAD)
        return -1;
    if (frame_size < (size_t)PP_HEADER_SIZE + header->length)
        return -1;
    *payload_out = frame + PP_HEADER_SIZE;
    return 0;
}

static int reply_error(struct pp_session *session, uint32_t sequence,
                       uint32_t code, uint8_t *reply, size_t reply_size)
{
    uint8_t payload[4];
    session->stats.errors++;
    put_u32(payload, code);
    return pp_encode(PP_REPLY_ERROR, sequence, payload, 4, reply, reply_size);
}

int pp_handle(struct pp_session *session, const struct pp_header *header,
              const uint8_t *payload, uint8_t *reply, size_t reply_size)
{
    if (!session || !header || !reply)
        return -1;
    if (header->length > 0 && !payload)
        return -1;

    session->stats.messages++;

    /* Sequence numbers must strictly increase within a session. The first
     * message of a session may use any sequence value. */
    if (session->started && header->sequence <= session->last_sequence)
        return reply_error(session, header->sequence, PP_ERR_SEQUENCE, reply, reply_size);
    session->started = 1;
    session->last_sequence = header->sequence;

    switch (header->type) {
    case PP_MSG_HELLO:
        session->greeted = 1;
        return pp_encode(PP_REPLY_OK, header->sequence, payload, header->length,
                         reply, reply_size);
    case PP_MSG_ECHO:
        if (!session->greeted)
            return reply_error(session, header->sequence, PP_ERR_NO_HELLO, reply, reply_size);
        session->stats.echoes++;
        session->stats.bytes_echoed += header->length;
        return pp_encode(PP_REPLY_OK, header->sequence, payload, header->length,
                         reply, reply_size);
    case PP_MSG_STATS: {
        uint8_t out[16];
        if (header->length != 0)
            return reply_error(session, header->sequence, PP_ERR_MALFORMED, reply, reply_size);
        if (!session->greeted)
            return reply_error(session, header->sequence, PP_ERR_NO_HELLO, reply, reply_size);
        put_u32(out + 0, session->stats.messages);
        put_u32(out + 4, session->stats.echoes);
        put_u32(out + 8, session->stats.bytes_echoed);
        put_u32(out + 12, session->stats.errors);
        return pp_encode(PP_REPLY_OK, header->sequence, out, 16, reply, reply_size);
    }
    case PP_MSG_BYE: {
        if (header->length != 0)
            return reply_error(session, header->sequence, PP_ERR_MALFORMED, reply, reply_size);
        if (!session->greeted)
            return reply_error(session, header->sequence, PP_ERR_NO_HELLO, reply, reply_size);
        int size = pp_encode(PP_REPLY_OK, header->sequence, NULL, 0, reply, reply_size);
        /* BYE ends the session: the next client starts from a clean state
         * and may restart sequence numbering at 1. */
        memset(session, 0, sizeof(*session));
        return size;
    }
    default:
        return reply_error(session, header->sequence, PP_ERR_UNKNOWN_TYPE, reply, reply_size);
    }
}
