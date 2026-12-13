#ifndef PORTPILOT_ECHO_CONTROL_H
#define PORTPILOT_ECHO_CONTROL_H

#include <stdint.h>

#define ECHO_CONTROL_NAME "portpilot_echo"
enum { ECHO_CONTROL_STATUS = 0x5101 };

struct echo_status {
    uint32_t heartbeats;
};

#endif
