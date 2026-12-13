#ifndef PORTPILOT_NATIVE_TIMER_H
#define PORTPILOT_NATIVE_TIMER_H

#ifdef __QNX__
#include <errno.h>
#include <signal.h>
#include <sys/neutrino.h>
#include <time.h>

static inline int start_pulse_timer(int coid, int code, int seconds)
{
    struct sigevent event;
    SIGEV_PULSE_INIT(&event, coid, SIGEV_PULSE_PRIO_INHERIT, code, 0);
    int timer = TimerCreate(CLOCK_MONOTONIC, &event);
    if (timer < 0)
        return -1;
    struct _itimer interval = {
        .nsec = (unsigned long long)seconds * 1000000000ULL,
        .interval_nsec = (unsigned long long)seconds * 1000000000ULL
    };
    if (TimerSettime(timer, 0, &interval, NULL) < 0) {
        int saved = errno;
        TimerDestroy(timer);
        errno = saved;
        return -1;
    }
    return timer;
}
#endif
#endif
