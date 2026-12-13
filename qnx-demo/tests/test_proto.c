/* Host tests for the PortPilot demo protocol (proto.c). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../proto.h"

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            failures++;                                                        \
        }                                                                      \
    } while (0)

static uint32_t reply_error_code(const uint8_t *frame)
{
    struct pp_header header;
    const uint8_t *payload = NULL;
    if (pp_decode(frame, PP_FRAME_SIZE, &header, &payload) < 0)
        return 0xffffffffu;
    if (header.type != PP_REPLY_ERROR || header.length != 4)
        return 0xfffffffeu;
    return (uint32_t)payload[0] | ((uint32_t)payload[1] << 8) |
           ((uint32_t)payload[2] << 16) | ((uint32_t)payload[3] << 24);
}

int main(void)
{
    uint8_t frame[PP_FRAME_SIZE];
    uint8_t reply[PP_FRAME_SIZE];
    struct pp_header header;
    const uint8_t *payload = NULL;

    /* Encode/decode round trip. */
    int size = pp_encode(PP_MSG_ECHO, 42, "abc", 3, frame, sizeof(frame));
    CHECK(size == PP_HEADER_SIZE + 3);
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    CHECK(header.type == PP_MSG_ECHO && header.sequence == 42 && header.length == 3);
    CHECK(memcmp(payload, "abc", 3) == 0);

    /* Truncated and oversized frames are rejected. */
    CHECK(pp_decode(frame, 4, &header, &payload) < 0);
    frame[2] = 0xff;
    frame[3] = 0x7f; /* length 0x7fff > PP_MAX_PAYLOAD */
    CHECK(pp_decode(frame, sizeof(frame), &header, &payload) < 0);
    CHECK(pp_encode(PP_MSG_ECHO, 1, "x", PP_MAX_PAYLOAD + 1, frame, sizeof(frame)) < 0);

    /* Session flow: ECHO before HELLO is an error; after HELLO it echoes. */
    struct pp_session session;
    memset(&session, 0, sizeof(session));

    size = pp_encode(PP_MSG_ECHO, 1, "hi", 2, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    int reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size > 0);
    CHECK(reply_error_code(reply) == PP_ERR_NO_HELLO);

    size = pp_encode(PP_MSG_HELLO, 2, "tester", 6, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE + 6);

    size = pp_encode(PP_MSG_ECHO, 3, "hello qnx", 9, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE + 9);
    CHECK(pp_decode(reply, (size_t)reply_size, &header, &payload) == 0);
    CHECK(header.type == PP_REPLY_OK && memcmp(payload, "hello qnx", 9) == 0);

    /* Replayed sequence numbers are rejected. */
    size = pp_encode(PP_MSG_ECHO, 3, "again", 5, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size > 0);
    CHECK(reply_error_code(reply) == PP_ERR_SEQUENCE);

    /* Stats reflect the session so far: 4 messages, 1 echo, 9 bytes, 2 errors. */
    size = pp_encode(PP_MSG_STATS, 4, NULL, 0, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE + 16);
    CHECK(pp_decode(reply, (size_t)reply_size, &header, &payload) == 0);
    CHECK(payload[0] == 5);  /* messages incl. this STATS request */
    CHECK(payload[4] == 1);  /* echoes   */
    CHECK(payload[8] == 9);  /* bytes    */
    CHECK(payload[12] == 2); /* errors   */

    /* Unknown types are errors, not crashes. */
    size = pp_encode(0x7777, 5, NULL, 0, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size > 0);
    CHECK(reply_error_code(reply) == PP_ERR_UNKNOWN_TYPE);

    /* STATS and BYE reject payloads (their layouts are empty). */
    size = pp_encode(PP_MSG_STATS, 6, "x", 1, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_error_code(reply) == PP_ERR_MALFORMED);

    size = pp_encode(PP_MSG_BYE, 7, "x", 1, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_error_code(reply) == PP_ERR_MALFORMED);

    /* BYE ends the session: ECHO afterwards needs a fresh HELLO, and the
     * next client may restart sequence numbering at 1. */
    size = pp_encode(PP_MSG_BYE, 8, NULL, 0, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE);
    CHECK(pp_decode(reply, (size_t)reply_size, &header, &payload) == 0);
    CHECK(header.type == PP_REPLY_OK);

    size = pp_encode(PP_MSG_ECHO, 1, "hi", 2, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_error_code(reply) == PP_ERR_NO_HELLO);

    /* The rejected ECHO consumed sequence 1, so the new HELLO uses 2. A
     * fresh client that starts with HELLO may use 1 (BYE reset the state). */
    size = pp_encode(PP_MSG_HELLO, 2, "second", 6, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE + 6);

    size = pp_encode(PP_MSG_ECHO, 3, "again", 5, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE + 5);

    /* After a clean BYE, the next client starts at sequence 1. */
    size = pp_encode(PP_MSG_BYE, 4, NULL, 0, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE);
    size = pp_encode(PP_MSG_HELLO, 1, "third", 5, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&session, &header, payload, reply, sizeof(reply));
    CHECK(reply_size == PP_HEADER_SIZE + 5);

    /* BYE before HELLO is an error, on a fresh session. */
    struct pp_session fresh;
    memset(&fresh, 0, sizeof(fresh));
    size = pp_encode(PP_MSG_BYE, 1, NULL, 0, frame, sizeof(frame));
    CHECK(pp_decode(frame, (size_t)size, &header, &payload) == 0);
    reply_size = pp_handle(&fresh, &header, payload, reply, sizeof(reply));
    CHECK(reply_error_code(reply) == PP_ERR_NO_HELLO);

    if (failures == 0)
        puts("test_proto: all checks passed");
    return failures == 0 ? 0 : 1;
}
