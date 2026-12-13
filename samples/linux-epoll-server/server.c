#define _GNU_SOURCE
#include "../common/echo.h"

#include <execinfo.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <syslog.h>

enum { LISTENER = MAX_CLIENTS, WAKE, TIMER, SIGNALS, EVENT_COUNT };

static void startup_diagnostics(void)
{
    FILE *proc = fopen("/proc/self/status", "r");
    if (proc) {
        char line[128];
        if (fgets(line, sizeof(line), proc))
            syslog(LOG_DEBUG, "Process status: %s", line);
        fclose(proc);
    }
    void *frames[8];
    int depth = backtrace(frames, (int)(sizeof(frames) / sizeof(frames[0])));
    syslog(LOG_DEBUG, "Captured %d startup stack frames", depth);
}

static int watch(int queue, int op, int fd, int slot, unsigned events)
{
    struct epoll_event event = {.events = events, .data.u32 = (unsigned)slot};
    return epoll_ctl(queue, op, fd, &event);
}

static int heartbeat_timer(void)
{
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (fd < 0)
        return -1;
    const struct itimerspec period = {.it_value = {2, 0}, .it_interval = {2, 0}};
    if (timerfd_settime(fd, 0, &period, NULL) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static int shutdown_signals(void)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0)
        return -1;
    return signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
}

static void accept_ready(int queue, int listener, struct client clients[MAX_CLIENTS])
{
    int slot = accept_peer(listener, clients);
    if (slot < 0) {
        if (!retry_io())
            syslog(LOG_WARNING, "accept: %s", strerror(errno));
        return;
    }
    if (watch(queue, EPOLL_CTL_ADD, clients[slot].fd, slot, EPOLLIN) < 0) {
        syslog(LOG_WARNING, "register client: %s", strerror(errno));
        close_client(&clients[slot]);
    }
}

static void client_ready(int queue, int slot, unsigned events, struct client *client)
{
    if ((events & EPOLLERR) || !echo_step(client) ||
        watch(queue, EPOLL_CTL_MOD, client->fd, slot,
              pending(client) ? EPOLLOUT : EPOLLIN) < 0) {
        close_client(client);
    }
}

static int serve(int queue, const int *fds)
{
    struct client clients[MAX_CLIENTS];
    for (int i = 0; i < MAX_CLIENTS; ++i)
        clients[i] = (struct client){.fd = -1};

    bool running = true;
    int result = 0;
    while (running) {
        struct epoll_event ready[EVENT_COUNT];
        int count = epoll_wait(queue, ready, EVENT_COUNT, -1);
        if (count < 0) {
            if (errno == EINTR)
                continue;
            perror("epoll wait");
            result = 1;
            break;
        }
        for (int i = 0; i < count && running; ++i) {
            int slot = (int)ready[i].data.u32;
            if (slot < MAX_CLIENTS) {
                client_ready(queue, slot, ready[i].events, &clients[slot]);
                continue;
            }
            const int fd = fds[slot - MAX_CLIENTS];
            uint64_t ticks;
            switch (slot) {
            case LISTENER:
                accept_ready(queue, fd, clients);
                break;
            case SIGNALS: {
                struct signalfd_siginfo signal_info;
                if (read(fd, &signal_info, sizeof(signal_info)) == sizeof(signal_info)) {
                    const uint64_t wake = 1;
                    if (write(fds[WAKE - MAX_CLIENTS], &wake, sizeof(wake)) != sizeof(wake)) {
                        perror("signal shutdown wakeup");
                        running = false;
                        result = 1;
                    }
                }
                break;
            }
            case WAKE:
                if (read(fd, &ticks, sizeof(ticks)) == sizeof(ticks))
                    running = false;
                break;
            case TIMER:
                if (read(fd, &ticks, sizeof(ticks)) == sizeof(ticks))
                    syslog(LOG_INFO, "Heartbeat: %llu expiration(s)", (unsigned long long)ticks);
                break;
            }
        }
    }
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        if (clients[i].fd >= 0)
            close_client(&clients[i]);
    }
    return result;
}

int main(int argc, char **argv)
{
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("ignore SIGPIPE");
        return 1;
    }
    (void)pthread_setname_np(pthread_self(), "echo-epoll");
    openlog("portpilot-linux", LOG_PID, LOG_USER);
    startup_diagnostics();

    int queue = epoll_create1(EPOLL_CLOEXEC);
    int fds[EVENT_COUNT - MAX_CLIENTS];
    for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); ++i)
        fds[i] = -1;
    int result = 1;
    if (queue < 0 ||
        (fds[LISTENER - MAX_CLIENTS] = listen_on(argc, argv)) < 0 ||
        (fds[SIGNALS - MAX_CLIENTS] = shutdown_signals()) < 0 ||
        (fds[TIMER - MAX_CLIENTS] = heartbeat_timer()) < 0 ||
        (fds[WAKE - MAX_CLIENTS] = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) < 0) {
        perror("initialize Linux echo server");
        goto cleanup;
    }

    for (int slot = LISTENER; slot < EVENT_COUNT; ++slot) {
        if (watch(queue, EPOLL_CTL_ADD, fds[slot - MAX_CLIENTS], slot, EPOLLIN) < 0) {
            perror("register source");
            goto cleanup;
        }
    }
    if (announce(fds[LISTENER - MAX_CLIENTS]) < 0) {
        perror("announce listener");
        goto cleanup;
    }
    result = serve(queue, fds);

cleanup:
    for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); ++i) {
        if (fds[i] >= 0)
            close(fds[i]);
    }
    if (queue >= 0)
        close(queue);
    closelog();
    return result;
}
