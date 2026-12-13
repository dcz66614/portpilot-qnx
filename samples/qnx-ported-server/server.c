#ifndef __QNX__
#define _POSIX_C_SOURCE 200809L
#endif

#include "../common/echo.h"
#include <poll.h>
#include <signal.h>
#include <string.h>

#ifdef __QNX__
#include "../../qnx-demo/native_timer.h"
#include "control.h"
#include <pthread.h>
#include <sys/dispatch.h>

enum { HEARTBEAT = _PULSE_CODE_MINAVAIL, CONTROL_STOP };

struct control {
    name_attach_t *name;
    int coid;
    int timer;
    pthread_t thread;
};

static void *control_loop(void *context)
{
    struct control *control = context;
    struct echo_status status = {0};
    for (;;) {
        union {
            uint16_t type;
            struct _pulse pulse;
        } input;
        struct _msg_info info;
        /* SDP 8.0 widened receive IDs to signed 64-bit rcvid_t. */
        rcvid_t rcvid = MsgReceive(control->name->chid, &input, sizeof(input), &info);
        if (rcvid < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (rcvid == 0) {
            switch (input.pulse.code) {
            case HEARTBEAT:
                ++status.heartbeats;
                printf("QNX echo heartbeat %u\n", (unsigned)status.heartbeats);
                fflush(stdout);
                break;
            case _PULSE_CODE_DISCONNECT:
                ConnectDetach(input.pulse.scoid);
                break;
            case CONTROL_STOP:
                return NULL;
            default:
                /* _PULSE_CODE_UNBLOCK and _PULSE_CODE_COIDDEATH need no
                 * action: status requests are answered immediately, so no
                 * client stays blocked on this channel. */
                break;
            }
        } else if (info.srcmsglen == sizeof(input.type) && input.type == ECHO_CONTROL_STATUS) {
            MsgReply(rcvid, EOK, &status, sizeof(status));
        } else {
            MsgError(rcvid, ENOSYS);
        }
    }
    return NULL;
}

static int control_start(struct control *control)
{
    control->name = name_attach(NULL, ECHO_CONTROL_NAME, 0);
    if (!control->name)
        return -1;
    control->coid = ConnectAttach(0, 0, control->name->chid, _NTO_SIDE_CHANNEL, 0);
    if (control->coid < 0)
        goto detach_name;
    control->timer = start_pulse_timer(control->coid, HEARTBEAT, 2);
    if (control->timer < 0)
        goto detach_connection;
    int error = pthread_create(&control->thread, NULL, control_loop, control);
    if (error == 0)
        return 0;
    errno = error;
    TimerDestroy(control->timer);
detach_connection:
    error = errno;
    ConnectDetach(control->coid);
    errno = error;
detach_name:
    error = errno;
    name_detach(control->name, 0);
    errno = error;
    return -1;
}

static int control_stop(struct control *control)
{
    TimerDestroy(control->timer);
    int sent = -1;
    for (int attempt = 0; attempt < 3 && sent < 0; ++attempt) {
        do {
            sent = MsgSendPulse(control->coid, -1, CONTROL_STOP, 0);
        } while (sent < 0 && errno == EINTR);
    }
    if (sent < 0) {
        /* The stop pulse could not be delivered. Detaching the name
         * destroys the channel, which wakes the receiver with an error so
         * the join below still confirms termination before any resource
         * the thread uses is released. Never detach the thread itself. */
        perror("send QNX control shutdown pulse; detaching name to wake receiver");
        name_detach(control->name, 0);
        control->name = NULL;
    }
    int error = pthread_join(control->thread, NULL);
    ConnectDetach(control->coid);
    if (control->name)
        name_detach(control->name, 0);
    return sent < 0 || error != 0;
}
#endif

static volatile sig_atomic_t interrupted;

static void stop(int signo)
{
    (void)signo;
    interrupted = 1;
}

static int serve(int listener)
{
    struct client clients[MAX_CLIENTS];
    struct pollfd fds[MAX_CLIENTS + 1];
    for (int i = 0; i < MAX_CLIENTS; ++i)
        clients[i] = (struct client){.fd = -1};
    fds[MAX_CLIENTS] = (struct pollfd){.fd = listener, .events = POLLIN};

    int result = 0;
    while (!interrupted) {
        for (int i = 0; i < MAX_CLIENTS; ++i)
            fds[i] = (struct pollfd){.fd = clients[i].fd,
                                     .events = pending(&clients[i]) ? POLLOUT : POLLIN};
        /* A finite wait also covers a signal delivered just before entering poll. */
        if (poll(fds, MAX_CLIENTS + 1, 250) < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            result = 1;
            break;
        }
        for (int i = 0; i < MAX_CLIENTS; ++i) {
            short events = fds[i].revents;
            if (events && ((events & (POLLERR | POLLNVAL)) || !echo_step(&clients[i])))
                close_client(&clients[i]);
        }
        if (fds[MAX_CLIENTS].revents & POLLIN)
            (void)accept_peer(listener, clients);
    }
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        if (clients[i].fd >= 0)
            close_client(&clients[i]);
    }
    return result;
}

int main(int argc, char **argv)
{
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) < 0 ||
        sigaction(SIGTERM, &action, NULL) < 0 ||
        signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("install signal handlers");
        return 1;
    }
    int listener = listen_on(argc, argv);
    if (listener < 0) {
        perror("initialize poll echo server");
        return 1;
    }
#ifdef __QNX__
    struct control control;
    if (control_start(&control) < 0) {
        perror("initialize QNX control channel");
        close(listener);
        return 1;
    }
#endif
    int result = 1;
    if (announce(listener) == 0)
        result = serve(listener);
    else
        perror("announce listener");
    close(listener);
#ifdef __QNX__
    if (control_stop(&control) != 0)
        result = 1;
#endif
    return result;
}
