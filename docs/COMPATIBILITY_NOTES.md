# QNX 8.0 compatibility notes behind the PortPilot rules

Short version of the reasoning encoded in `portpilot/rules.json`. Anything
version-dependent is flagged in the rule itself as "verify against your SDP
headers" — treat this page as orientation, not a substitute for the SDP 8.0
documentation.

## The big one: io-pkt is gone, io-sock is the stack

QNX OS 8.0 ships **io-sock** as its network stack; the legacy io-pkt stack
(and io-net startup commands, `npm-*` drivers) does not carry over. Practical
consequences for ports:

- BSD socket code mostly ports, but socket options, `MSG_*` flags, resolver
  hints (`AI_*`), and raw/packet socket behavior need target testing.
- Link socket applications against the shared `libsocket` (`-lsocket`).
- `accept4()` is documented for io-sock; `SO_REUSEPORT` and `sendfile`
  semantics need verification per target configuration.

PortPilot rules: `NET-IOPKT`, `NET-PACKET`, `NET-MSG-FLAGS`, `NET-AI-FLAGS`,
`NET-REUSEPORT`, `NET-ACCEPT4`, `NET-SENDFILE`, `BUILD-LIBS`.

## Event loops: descriptors vs channels

Linux services tend to unify everything into one `epoll` set: sockets,
`eventfd` wakeups, `timerfd` timers, `signalfd` signals. QNX splits the
world in two:

- **Descriptor readiness** — `poll()`/`select()` work fine for sockets and
  pipes. An `epoll` loop usually becomes a `poll()` loop with explicit
  edge-triggered handling reworked (level-triggered semantics, partial
  writes).
- **Native events** — timers, control messages, and notifications arrive as
  **pulses and messages on channels** (`ChannelCreate`, `MsgReceive`,
  `MsgSendPulse`, `TimerCreate` + `SIGEV_PULSE`). The idiomatic QNX design
  runs a receiver thread on a channel and bridges to the descriptor loop
  only where needed.

`eventfd` maps to a nonblocking pipe (pollable) or a pulse (channel);
`signalfd` maps to a `sigwaitinfo()` thread; `timerfd` maps to
`timer_create()`/`TimerCreate()` with `SIGEV_PULSE` and explicit overrun
accounting (`timer_getoverrun()`).

PortPilot rules: `API-EPOLL`, `API-EVENTFD`, `API-SIGNALFD`, `API-TIMERFD`,
`API-INOTIFY`, `API-URING`, `QNX-PULSES`.

## /proc and /sys are Linux interfaces

QNX has a `/proc` filesystem for process introspection (`/proc/<pid>/as`
and friends), but Linux files such as `/proc/cpuinfo`, `/proc/meminfo`, and
`/proc/self/status` do not exist, and there is no Linux-style sysfs.
Replacements: `sysconf()`/`confstr()` for documented system properties,
process-manager interfaces for process state, and — for device state — a
**resource manager** exposing a device path with `devctl()` commands, which
is the QNX-native way to publish driver state (see `qnx-demo/`).

PortPilot rules: `FS-PROC`, `FS-SYS`, `QNX-IOCTL`.

## IPC and logging the QNX way

- Request/response IPC: **message passing** (`name_attach`, `MsgSend`,
  `MsgReceive`, `MsgReply`) with priority inheritance built in — usually a
  better fit than System V queues or socket pairs for local services.
- Shared memory: POSIX `shm_open()` works; design object lifetime
  explicitly.
- Logging: `syslog` code ports, but **slog2** (`slog2_register`,
  `slog2c`, `slog2info`) is the native structured logger.
- Daemon setup: review foreground execution under a supervisor;
  `procmgr_daemon()` exists when daemonizing is really needed.

PortPilot rules: `QNX-SYSVIPC`, `QNX-LOGGING`, `QNX-DAEMON`.

## Scheduling and synchronization

Linux-only policies (`SCHED_DEADLINE`, `SCHED_BATCH`) and direct `futex`
use have no QNX equivalents. QNX scheduling is priority-based
(`SCHED_FIFO`/`SCHED_RR`/default) with mutex priority inheritance
(`PTHREAD_PRIO_INHERIT`) as the standard tool against priority inversion.
Thread cancellation exists but cancellation points differ — cooperative
shutdown is the safer port. `gettid()` does exist on QNX 8.0 (`<process.h>`,
libc), but it returns a QNX thread ID, not a Linux kernel tid — PortPilot
reports it as `info` for review rather than as a blocker; raw
`syscall(SYS_...)` calls remain blockers.

PortPilot rules: `API-SCHED`, `API-FUTEX`, `POSIX-CANCEL`, `API-TID`,
`API-GETTID`.

## glibc is not the C library

QNX's C library is POSIX-oriented. GNU extensions split three ways:

- **No glibc equivalent:** `execinfo.h` and its `backtrace()` API (QNX
  documents a separate legacy `libbacktrace` with a different interface —
  it is not a drop-in replacement; use GDB or `dumper` for diagnostics),
  `program_invocation_name`, `strdupa`, `error()`, and obstack.
- **Present but check the details:** `getline`, `asprintf`,
  `pthread_setname_np` — QNX documents these; feature macros, signatures,
  and limits matter.
- **Allocator-specific:** `mallopt` options differ between allocators.

PortPilot marks the second group `info`/`medium` rather than crying wolf,
and reserves `blocker` for the first group.

PortPilot rules: `GNU-*`, `HDR-EXECINFO`.

## Build files are part of the port

`-lpthread`, `-lrt`, `-ldl` link lines and hardcoded `/usr/include` paths
are glibc-host assumptions. With `qcc`, standard libraries come from the
target sysroot (`QNX_TARGET`); socket code links `-lsocket`. PortPilot
scans Makefiles/CMakeLists and generates a `qcc`-based CMake toolchain file
or Make fragment to start from.

PortPilot rules: `BUILD-LIBS`, `BUILD-INCLUDE`.
