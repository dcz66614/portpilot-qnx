#ifndef PORTPILOT_PROTO_H
#define PORTPILOT_PROTO_H

#include <stddef.h>
#include <stdint.h>

/*
 * Typed message protocol for the PortPilot QNX demo.
 *
 * On QNX the messages below travel over native message passing
 * (MsgSend/MsgReceive). The encode/decode and state machine in proto.c are
 * plain C with no OS dependency, so they are unit-tested on the host and
 * reused unchanged on the target.
 *
 * Wire layout (all integers little-endian, fixed size, no padding):
 *   offset 0: uint16 type
 *   offset 2: uint16 length  (payload bytes that follow the header)
 *   offset 4: uint32 sequence
 *   offset 8: payload[length]
 */

enum {
    PP_MSG_HELLO = 0x5001, /* client -> server: payload = client name   */
    PP_MSG_ECHO = 0x5002,  /* client -> server: payload = bytes to echo */
    PP_MSG_STATS = 0x5003, /* client -> server: no payload              */
    PP_MSG_BYE = 0x5004    /* client -> server: no payload              */
};

enum {
    PP_REPLY_OK = 0x5101,    /* payload = echoed bytes (ECHO) or stats  */
    PP_REPLY_ERROR = 0x5102  /* payload = uint32 error code             */
};

enum {
    PP_MAX_PAYLOAD = 512,
    PP_HEADER_SIZE = 8,
    PP_FRAME_SIZE = PP_HEADER_SIZE + PP_MAX_PAYLOAD
};

struct pp_header {
    uint16_t type;
    uint16_t length;
    uint32_t sequence;
};

struct pp_stats {
    uint32_t messages;
    uint32_t echoes;
    uint32_t bytes_echoed;
    uint32_t errors;
};

/* Server-side session state. One per connected client. A successful BYE
 * resets the session to its initial state, so the slot can serve the next
 * client (whose HELLO may restart sequence numbering). */
struct pp_session {
    int greeted;           /* HELLO received                       */
    int started;           /* at least one request accepted        */
    uint32_t last_sequence;
    struct pp_stats stats;
};

/* Encode header+payload into out (PP_FRAME_SIZE bytes). Returns frame size
 * or -1 on bad input. */
int pp_encode(uint16_t type, uint32_t sequence, const void *payload,
              uint16_t length, uint8_t *out, size_t out_size);

/* Decode a frame. Returns 0 on success, -1 on truncated/invalid input.
 * payload_out points into frame (no copy). */
int pp_decode(const uint8_t *frame, size_t frame_size, struct pp_header *header,
              const uint8_t **payload_out);

/* Apply one decoded request to a session and build the reply frame.
 * Returns reply frame size, or -1 if the request itself is malformed
 * (caller should reply PP_REPLY_ERROR with PP_ERR_MALFORMED). */
enum {
    PP_ERR_MALFORMED = 1,
    PP_ERR_NO_HELLO = 2,
    PP_ERR_SEQUENCE = 3,
    PP_ERR_UNKNOWN_TYPE = 4
};

int pp_handle(struct pp_session *session, const struct pp_header *header,
              const uint8_t *payload, uint8_t *reply, size_t reply_size);

#endif
