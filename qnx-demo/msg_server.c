/*
 * PortPilot QNX demo: message-passing server.
 *
 * On QNX this registers the name "portpilot_demo" with name_attach() and
 * serves typed messages (proto.h) with MsgReceive()/MsgReply(), plus a
 * 1-second pulse heartbeat on the same channel — the native QNX pattern
 * that replaces Linux eventfd/timerfd plumbing.
 *
 * Design notes:
 * - One pp_session per connected client, keyed by the connection's scoid
 *   from struct _msg_info. A slot is released when the client disconnects
 *   (_PULSE_CODE_DISCONNECT) or finishes with BYE, so the next client
 *   starts from a clean session and may restart sequence numbering.
 * - Every message is answered immediately (no blocking work between
 *   MsgReceive and MsgReply), so _PULSE_CODE_UNBLOCK needs no action: a
 *   client can only be unblocked while this server is already replying.
 *   _PULSE_CODE_COIDDEATH is likewise informational here. Both are
 *   deliberately ignored.
 * - The successful MsgReply() status carries the encoded reply length;
 *   the client validates it before decoding.
 *
 * On a non-QNX host it prints build guidance and exits, so `make host`
 * stays green everywhere.
 */

#include <stdio.h>

#ifdef __QNX__

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "native_timer.h"
#include "proto.h"

enum { HEARTBEAT = _PULSE_CODE_MINAVAIL, MAX_SESSIONS = 8 };

struct session_slot {
    int in_use;
    int scoid;
    struct pp_session session;
};

static struct session_slot *find_session(struct session_slot *slots, int scoid)
{
    for (int i = 0; i < MAX_SESSIONS; ++i) {
        if (slots[i].in_use && slots[i].scoid == scoid)
            return &slots[i];
    }
    return NULL;
}

static struct session_slot *open_session(struct session_slot *slots, int scoid)
{
    struct session_slot *slot = find_session(slots, scoid);
    if (slot)
        return slot;
    for (int i = 0; i < MAX_SESSIONS; ++i) {
        if (!slots[i].in_use) {
            slots[i].in_use = 1;
            slots[i].scoid = scoid;
            memset(&slots[i].session, 0, sizeof(slots[i].session));
            return &slots[i];
        }
    }
    return NULL;
}

static void close_session(struct session_slot *slots, int scoid)
{
    struct session_slot *slot = find_session(slots, scoid);
    if (slot) {
        slot->in_use = 0;
        memset(&slot->session, 0, sizeof(slot->session));
    }
}

static int reply_malformed(rcvid_t rcvid)
{
    uint8_t err[4] = {PP_ERR_MALFORMED, 0, 0, 0};
    uint8_t reply[PP_FRAME_SIZE];
    int size = pp_encode(PP_REPLY_ERROR, 0, err, 4, reply, sizeof(reply));
    if (size < 0 || MsgReply(rcvid, size, reply, size) < 0)
        return MsgError(rcvid, EIO);
    return 0;
}

int main(void)
{
    name_attach_t *attach = name_attach(NULL, "portpilot_demo", 0);
    if (!attach) {
        perror("name_attach");
        return 1;
    }
    int coid = ConnectAttach(0, 0, attach->chid, _NTO_SIDE_CHANNEL, 0);
    if (coid < 0) {
        perror("ConnectAttach");
        name_detach(attach, 0);
        return 1;
    }
    int timer = start_pulse_timer(coid, HEARTBEAT, 1);
    if (timer < 0) {
        perror("start_pulse_timer");
        ConnectDetach(coid);
        name_detach(attach, 0);
        return 1;
    }

    printf("portpilot_demo server ready (channel %d)\n", attach->chid);
    fflush(stdout);

    struct session_slot slots[MAX_SESSIONS];
    memset(slots, 0, sizeof(slots));
    unsigned heartbeats = 0;
    int result = 0;

    for (;;) {
        union {
            struct _pulse pulse;
            uint8_t frame[PP_FRAME_SIZE];
        } input;
        struct _msg_info info;
        /* SDP 8.0 widened receive IDs to signed 64-bit rcvid_t. */
        rcvid_t rcvid = MsgReceive(attach->chid, &input, sizeof(input), &info);
        if (rcvid < 0) {
            if (errno == EINTR)
                continue;
            perror("MsgReceive");
            result = 1;
            break;
        }
        if (rcvid == 0) { /* pulse */
            if (input.pulse.code == HEARTBEAT) {
                unsigned messages = 0, echoes = 0;
                for (int i = 0; i < MAX_SESSIONS; ++i) {
                    if (slots[i].in_use) {
                        messages += slots[i].session.stats.messages;
                        echoes += slots[i].session.stats.echoes;
                    }
                }
                ++heartbeats;
                printf("heartbeat %u (messages=%u echoes=%u)\n", heartbeats,
                       messages, echoes);
                fflush(stdout);
            } else if (input.pulse.code == _PULSE_CODE_DISCONNECT) {
                close_session(slots, input.pulse.scoid);
                ConnectDetach(input.pulse.scoid);
            }
            /* _PULSE_CODE_UNBLOCK / _PULSE_CODE_COIDDEATH: deliberately
             * ignored (see design notes above). */
            continue;
        }
        /* Reject truncated messages: srcmsglen > msglen means the frame
         * did not fit the receive buffer. */
        if (info.srcmsglen > info.msglen || info.msglen < 0) {
            reply_malformed(rcvid);
            continue;
        }
        struct session_slot *slot = open_session(slots, info.scoid);
        if (!slot) {
            MsgError(rcvid, EAGAIN);
            continue;
        }
        struct pp_header header;
        const uint8_t *payload = NULL;
        uint8_t reply[PP_FRAME_SIZE];
        int reply_size;
        if (pp_decode(input.frame, (size_t)info.msglen, &header, &payload) < 0 ||
            info.msglen != PP_HEADER_SIZE + header.length) {
            reply_malformed(rcvid);
            continue;
        }
        reply_size = pp_handle(&slot->session, &header, payload, reply, sizeof(reply));
        if (reply_size < 0 || MsgReply(rcvid, reply_size, reply, reply_size) < 0) {
            MsgError(rcvid, EIO);
            continue;
        }
        if (header.type == PP_MSG_BYE && reply_size >= 2 &&
            (uint16_t)(reply[0] | ((uint16_t)reply[1] << 8)) == PP_REPLY_OK)
            close_session(slots, info.scoid);
    }

    TimerDestroy(timer);
    ConnectDetach(coid);
    name_detach(attach, 0);
    return result;
}

#else

int main(void)
{
    puts("msg_server is a QNX target program.");
    puts("Build it with: source ~/qnx800/qnxsdp-env.sh && make qnx ARCH=x86_64");
    puts("The protocol logic it uses is host-tested: make test");
    return 0;
}

#endif
