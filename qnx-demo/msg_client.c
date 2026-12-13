/*
 * PortPilot QNX demo: message-passing client.
 *
 * Connects to the "portpilot_demo" server with name_open(), then runs a
 * scripted exchange (HELLO, ECHO x2, STATS, BYE) with MsgSend(), verifying
 * every reply: status-carried reply length, reply type, sequence number,
 * echoed payload, and the four STATS counters. Exit status 0 means the
 * full exchange matched expectations, which makes the client usable as an
 * automated on-target check.
 */

#include <stdio.h>

#ifdef __QNX__

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "proto.h"

static int exchange(int coid, uint16_t type, uint32_t sequence,
                    const void *payload, uint16_t length,
                    struct pp_header *reply_header, const uint8_t **reply_payload,
                    uint8_t *reply_frame)
{
    uint8_t frame[PP_FRAME_SIZE];
    int size = pp_encode(type, sequence, payload, length, frame, sizeof(frame));
    if (size < 0)
        return -1;
    /* The server returns the encoded reply length as the MsgReply status;
     * decode exactly that many bytes, never the whole buffer. */
    int status = MsgSend(coid, frame, size, reply_frame, PP_FRAME_SIZE);
    if (status <= 0 || status > PP_FRAME_SIZE)
        return -1;
    if (pp_decode(reply_frame, (size_t)status, reply_header, reply_payload) < 0)
        return -1;
    if (reply_header->sequence != sequence)
        return -1;
    return 0;
}

static uint32_t stat_at(const uint8_t *payload, int index)
{
    const uint8_t *p = payload + index * 4;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

int main(void)
{
    int coid = name_open("portpilot_demo", 0);
    if (coid < 0) {
        perror("name_open");
        return 1;
    }

    uint8_t reply_frame[PP_FRAME_SIZE];
    struct pp_header header;
    const uint8_t *payload = NULL;
    const char *name = "portpilot-client";
    const char *text1 = "hello qnx";   /* 9 bytes  */
    const char *text2 = "qnx pulses";  /* 10 bytes */
    int failures = 0;

    if (exchange(coid, PP_MSG_HELLO, 1, name, (uint16_t)strlen(name),
                 &header, &payload, reply_frame) < 0 || header.type != PP_REPLY_OK ||
        header.length != strlen(name) || memcmp(payload, name, header.length) != 0) {
        puts("FAIL hello");
        failures++;
    } else {
        printf("HELLO ok (%u bytes)\n", header.length);
    }

    if (exchange(coid, PP_MSG_ECHO, 2, text1, (uint16_t)strlen(text1),
                 &header, &payload, reply_frame) < 0 || header.type != PP_REPLY_OK ||
        header.length != strlen(text1) || memcmp(payload, text1, header.length) != 0) {
        puts("FAIL echo 1");
        failures++;
    } else {
        printf("ECHO ok: %.*s\n", header.length, payload);
    }

    if (exchange(coid, PP_MSG_ECHO, 3, text2, (uint16_t)strlen(text2),
                 &header, &payload, reply_frame) < 0 || header.type != PP_REPLY_OK ||
        header.length != strlen(text2) || memcmp(payload, text2, header.length) != 0) {
        puts("FAIL echo 2");
        failures++;
    } else {
        printf("ECHO ok: %.*s\n", header.length, payload);
    }

    /* At STATS the session has seen 4 messages (HELLO, 2x ECHO, STATS),
     * 2 echoes, 19 echoed bytes, 0 errors. */
    if (exchange(coid, PP_MSG_STATS, 4, NULL, 0, &header, &payload, reply_frame) < 0 ||
        header.type != PP_REPLY_OK || header.length != 16 ||
        stat_at(payload, 0) != 4 || stat_at(payload, 1) != 2 ||
        stat_at(payload, 2) != 19 || stat_at(payload, 3) != 0) {
        puts("FAIL stats");
        failures++;
    } else {
        printf("STATS ok (messages=%u echoes=%u bytes=%u errors=%u)\n",
               stat_at(payload, 0), stat_at(payload, 1),
               stat_at(payload, 2), stat_at(payload, 3));
    }

    if (exchange(coid, PP_MSG_BYE, 5, NULL, 0, &header, &payload, reply_frame) < 0 ||
        header.type != PP_REPLY_OK || header.length != 0) {
        puts("FAIL bye");
        failures++;
    } else {
        puts("BYE ok");
    }

    name_close(coid);
    if (failures == 0)
        puts("msg_client: all exchanges passed");
    return failures == 0 ? 0 : 1;
}

#else

int main(void)
{
    puts("msg_client is a QNX target program.");
    puts("Build it with: source ~/qnx800/qnxsdp-env.sh && make qnx ARCH=x86_64");
    puts("The protocol logic it uses is host-tested: make test");
    return 0;
}

#endif
