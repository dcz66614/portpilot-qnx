# PortPilot for QNX

PortPilot scans a C/C++ codebase and produces a QNX 8.0 porting plan. It detects the Linux-only APIs, io-pkt-era assumptions, Linux `/proc` dependencies, and glibc-isms covered by its 52 rules. Each finding gives a severity, the reason the construct breaks or behaves differently on QNX 8.0, and a recommended QNX-native alternative. PortPilot also generates a `qcc` toolchain starter configuration for the ported build.

PortPilot is a host tool for engineers moving POSIX/Linux services to QNX SDP 8.0 (QNX Everywhere). It runs anywhere Python 3.10+ runs, with zero third-party dependencies.

PortPilot is intended for embedded software teams evaluating an existing Linux service before committing to a QNX migration. Developers can run the analyzer before setting up the QNX build, identify known platform-specific dependencies, export a Markdown migration checklist, and use severity-based exit codes to detect known portability regressions in CI. Rather than replacing the compiler or QNX documentation, PortPilot connects early source inspection to native implementation choices and subsequent target verification.

## Quickstart

```sh
git clone https://github.com/dcz66614/portpilot-qnx.git && cd portpilot-qnx

# 1. Scan the bundled Linux sample (an epoll echo server)
python3 -m portpilot scan samples/linux-epoll-server

# 2. Scan the QNX-ported version — no blockers
python3 -m portpilot scan samples/qnx-ported-server --fail-on blocker

# 3. Generate a QNX CMake toolchain file and run the test suite
python3 -m portpilot scan samples/qnx-ported-server --toolchain cmake
make test
```

## Sample report output

```
PortPilot for QNX — SDP 8.0 porting report
Scanned 2 file(s). 14 blocker, 0 warning, 8 info.
Estimated effort: 7.16 days (5.37–10.74 days).

server.c
  9: BLOCKER HDR-EPOLL — Linux epoll header [sys/epoll.h]
    Use <poll.h> or isolate a QNX pulse backend behind the event-loop interface.
  39: BLOCKER API-TIMERFD — timerfd timer [timerfd_create(]
    Use timer_create() with SIGEV_PULSE on QNX, receive the pulse on a channel, and revisit overrun accounting.
```

Real output from `samples/linux-epoll-server`, captured 2026-12-13. The ported sample scans at 0 blocker, 0 warning, 1 info, an estimated 0.02 days.

CLI options:

- `--format text|json|md`: select the output format. The md format produces a Markdown checkbox porting checklist.
- `--fail-on blocker|warning`: enable CI gating by severity threshold.
- `--toolchain cmake|make`: emit a QNX cross-build starter configuration.
- `python3 -m portpilot rules`: list the full rule database.

## How it works

- Comment- and literal-aware C/C++ lexer: masks comments and literals while preserving line numbers so code-scope findings do not trigger on commented-out code or string contents, except for rules that intentionally inspect string literals (such as `/proc/...` paths) and `#include` lines. Member calls (`obj.epoll_wait()`, `obj->clone()`) are recognized and skipped, while qualified calls (`::epoll_wait()`) still match.
- QNX 8.0 rule database (`portpilot/rules.json`, 52 rules): encodes QNX 8.0 porting knowledge across Linux-only headers and APIs (epoll, eventfd, signalfd, timerfd, inotify, io_uring, futex, namespaces), the io-pkt → io-sock migration (QNX OS 8.0 ships io-sock only), Linux procfs/sysfs paths, glibc extensions, POSIX/socket differences to verify, build-file smells (`-lpthread`, hardcoded `/usr/include`), and positive QNX opportunities (pulses, message passing, resource managers, `devctl`, slog2, procmgr). Every rule states why it matters, the QNX-native fix, a confidence level, and a documentation pointer; version-dependent facts are marked "verify against your SDP headers" rather than asserted.
- Effort estimation heuristic: estimates effort using blocker ≈ 0.5 d, warning ≈ 0.1 d, and info ≈ 0.02 d, reported as a range. This figure is a planning heuristic, not a promise.

## Repository contents: end-to-end porting loop

| Component | What It Demonstrates |
|---|---|
| `samples/linux-epoll-server/` | A realistic Linux service using epoll, eventfd, timerfd, signalfd, `/proc`, and backtrace. |
| `samples/qnx-ported-server/` | The same service ported to a `poll()` loop, QNX pulse timer, and `name_attach` message-passing control channel under `#ifdef __QNX__`. Scans with zero blockers (0/0/1); host build verified; QNX build provided via `qcc` Makefile and CMake targets. |
| `qnx-demo/` | QNX-target demo with a message-passing client/server (`MsgSend`/`MsgReceive`/`MsgReply`, pulse heartbeat) and a resource manager exposing `/dev/portpilot` with `devctl`. Protocol logic is host-unit-tested; QNX build uses `qcc`; `scripts/build_image.sh` builds a QEMU image with `mkqnximage`, boots it, and runs the on-target checks via the serial console. |
| `tutorial/` | Codelab: *Port your first POSIX service to QNX 8.0 with PortPilot*. |

## Build and run instructions

- QNX version: QNX SDP 8.0 (free non-commercial license via [QNX Everywhere](https://www.qnx.com/products/everywhere/)).
- Target: QEMU x86_64 (`mkqnximage --type=qemu --arch=x86_64`), target-verified (see below); the build files also support `aarch64le`, which was not target-verified for this submission.
- Toolchain: `qcc`/`q++` from SDP 8.0 (`-Vgcc_ntox86_64`, `-Vgcc_ntoaarch64le`); the host tool requires Python 3.10+ only.

```sh
# Host: tool + tests + sample builds
make test

# QNX target demo (after installing SDP 8.0)
source ~/qnx800/qnxsdp-env.sh
make -C qnx-demo qnx ARCH=x86_64
make -C samples/qnx-ported-server qnx ARCH=x86_64

# Bootable QEMU image with the demo + run instructions
make -C qnx-demo image
```

## Evidence of QNX use

- `portpilot/rules.json`: QNX 8.0-specific analysis output for io-sock migration, message passing, pulses, resource managers, `devctl`, slog2, procmgr, and `qcc` build rules.
- `qnx-demo/msg_server.c`, `msg_client.c`: QNX Neutrino message passing using `name_attach`, `MsgSend`/`MsgReceive`/`MsgReply`, and a `TimerCreate` + `SIGEV_PULSE` heartbeat (`native_timer.h`).
- `qnx-demo/resmgr_portpilot.c`: resource manager using `resmgr_attach`, `iofunc`, `dispatch_block`/`dispatch_handler`, and custom `devctl` commands.
- `samples/qnx-ported-server/`: ported service with a QNX pulse timer, a message-passing control channel, and `qcc` Makefile targets.
- Generated `qnx-toolchain.cmake`: `qcc`-based cross-compilation toolchain that honors `QNX_HOST`/`QNX_TARGET`.

## Verification status

Host verification, 2026-12-13, clean rebuild. `make test` passes. It covers 31 Python unittests (lexer, rules, golden sample scans, toolchain determinism, and CLI behavior), the C protocol test suite, and both sample builds. Running `make demo` reproduces the before and after results above (14 detected blockers to 0).

Target verification, 2026-12-14, QNX SDP 8.0:

- QNX OS: 8.0.0; target: QEMU x86_64 (mkqnximage); compiler: `qcc` / gcc_ntox86_64 12.2.0.
- `msg_server`, `msg_client`, and `resmgr_portpilot` compiled cleanly with `qcc`.
- Message exchanges: PASS (`msg_client: all exchanges passed`).
- Resource manager read/write: PASS (`/dev/portpilot` counter 0 → 1).

Raw logs from that run are in [`qnx-demo/evidence/`](qnx-demo/evidence/): the qcc build log, the mkqnximage log, the QEMU serial boot log, and the on-target run log. The target run exercised the native QNX demo (message passing + resource manager). The ported echo server itself is host-verified and builds with the `qcc` Makefile/CMake targets; it was not separately run on target for this submission. The QNX-target build and QEMU boot run through `make -C qnx-demo image`, which requires an SDP 8.0 installation.

## Limitations (honest)

- Lexical analysis scope: The analyzer is lexical rather than a compiler. It does not expand macros, evaluate preprocessor conditionals, or resolve typedefs. Inactive preprocessor branches are still scanned, macro-wrapped APIs can evade detection, user-defined functions sharing names with Linux APIs can produce false positives, and headers included indirectly through other headers are seen only when those files are inside the scanned tree. A clean scan is necessary but not sufficient; always compile with `qcc` and test on target.
- Version-dependent rules: Rules marked `medium` confidence describe version-dependent behavior and should be verified against your SDP 8.0 headers.
- Target environment requirements: Building and running the QNX demo requires an SDP 8.0 installation (free license; see the codelab). The host tool, samples, and protocol tests require only Python 3.10+ and a C compiler.

## License

MIT. See [LICENSE](LICENSE).
