# Codelab: Port your first POSIX service to QNX 8.0 with PortPilot

**Time:** ~45 minutes · **You need:** Python 3.10+ (any host OS — the PortPilot CLI is cross-platform) and, for Steps 2–4, a Linux environment with a C compiler (the "before" sample is a Linux epoll server; use Linux, a Linux VM, or WSL). Steps 5–7 additionally need the free QNX SDP 8.0 license (Step 1). Everything before Step 5 works without it.

You will take a small Linux TCP echo server built on `epoll`, `eventfd`, `timerfd`, and `signalfd`, scan it with PortPilot, fix every blocker, build the ported version with `qcc`, and run it on QNX 8.0 in QEMU — finishing with a native QNX message-passing control channel and a pulse heartbeat.

---

## Step 1 — Get QNX SDP 8.0 (free)

QNX Everywhere gives individuals a free non-commercial SDP 8.0 license:

1. Create a myQNX account and request the license: <https://www.qnx.com/getqnx> (QNX's own walkthrough: <https://qnx.github.io/codelabs/get-non-commercial-qnx-license/index.html>).
2. Accept and deploy the license in myQNX License Manager.
3. Download QNX Software Center for your host, sign in, and install **QNX SDP 8.0** (default location `~/qnx800`).
4. Verify:

   ```sh
   source ~/qnx800/qnxsdp-env.sh
   qcc --version
   mkqnximage --help | head -5
   ```

*Checkpoint:* `qcc` prints its version and `QNX_HOST`/`QNX_TARGET` are set.

## Step 2 — Meet the patient

```sh
git clone <this-repo> && cd portpilot-qnx
make -C samples/linux-epoll-server
./samples/linux-epoll-server/build/echo-linux 8080 &
printf 'hello\n' | nc 127.0.0.1 8080   # -> hello
kill %1
```

Open `samples/linux-epoll-server/server.c`. It is a perfectly reasonable Linux service — and almost everything interesting in it is Linux-specific: one `epoll` set unifies the listener, clients, an `eventfd` wakeup, a `timerfd` heartbeat, and a `signalfd` shutdown path; startup diagnostics read `/proc/self/status` and call `backtrace()`.

## Step 3 — Scan it

```sh
python3 -m portpilot scan samples/linux-epoll-server
```

You should see blockers for the epoll/eventfd/timerfd/signalfd headers and calls, the `/proc/self/status` literal, and `backtrace`/`execinfo.h` — each with the QNX-native replacement. Get the same report as a checklist and as JSON:

```sh
python3 -m portpilot scan samples/linux-epoll-server --format md --out PORTING.md
python3 -m portpilot scan samples/linux-epoll-server --format json | head -40
```

*Checkpoint:* the report lists 14 blockers and an effort estimate of 7.16 days. The scanner walks the directory you give it and does not follow `#include`s, so check the shared socket header separately:

```sh
python3 -m portpilot scan samples/common
# Scanned 1 file(s). 0 blocker, 0 warning, 0 info.
```

`samples/common/echo.h` is portable POSIX and stays untouched. That is the point of the tool — it separates real porting work from code that already ports.

## Step 4 — Fix the blockers

Work through `PORTING.md`. The pattern repeats: Linux unifies events as readable descriptors; QNX splits descriptor readiness (`poll()`) from native events (channels, pulses, messages). The finished port is in `samples/qnx-ported-server/` — diff it against the original as you go:

1. **epoll → poll().** The event loop becomes a `poll()` over the listener and client sockets. Both versions use level-triggered readiness (the Linux sample never enables `EPOLLET`); what changes is the registration and dispatch mechanics — an explicit `pollfd` array rebuilt each iteration, with partial writes handled by flipping `POLLIN`/`POLLOUT` per client.
2. **signalfd → sigaction + flag.** SIGINT/SIGTERM set a `sig_atomic_t` flag; the finite `poll()` timeout (250 ms) bounds shutdown latency.
3. **timerfd → pulse timer (QNX).** Under `#ifdef __QNXNTO__`, a `TimerCreate()` + `SIGEV_PULSE` timer delivers heartbeats to a channel (`qnx-demo/native_timer.h`).
4. **eventfd wakeup → message passing (QNX).** A control thread runs `name_attach("portpilot_echo")` and answers status requests with `MsgReceive()`/`MsgReply()`; shutdown is a stop pulse. On the host this block compiles out and the server is plain POSIX.
5. **/proc + backtrace → deleted.** Startup diagnostics that only existed for Linux introspection are removed rather than emulated; on QNX you would use `slog2` for logging and GDB/dumper for post-mortem work.
6. **syslog → keep or slog2.** `syslog` ports; the report's `QNX-LOGGING` info finding points at `slog2` if you want native structured logs.

Rescan until clean:

```sh
python3 -m portpilot scan samples/qnx-ported-server --fail-on blocker
echo "exit: $?"   # 0 — no blockers
```

*Checkpoint:* exit code 0, with the verified summary `0 blocker, 0 warning, 1 info` and an estimated effort of 0.02 days. The one remaining `info` finding (consider a pulse-driven loop) is a suggestion, not a blocker.

## Step 5 — Build with qcc

```sh
source ~/qnx800/qnxsdp-env.sh
make -C samples/qnx-ported-server qnx ARCH=x86_64
make -C qnx-demo qnx ARCH=x86_64
```

Both build with `qcc -Vgcc_ntox86_64`. Only the echo server links `-lsocket` (it uses io-sock sockets); the message-passing demo and resource manager use native QNX services and need no socket library. Generate a CMake toolchain file and configure the ported sample's CMake project with it:

```sh
python3 -m portpilot scan samples/qnx-ported-server --toolchain cmake
cmake -DCMAKE_TOOLCHAIN_FILE=qnx-toolchain.cmake -DQNX_ARCH=x86_64 \
      -S samples/qnx-ported-server -B build-qnx
cmake --build build-qnx
```

*Checkpoint:* `build/x86_64/echo-qnx`, `msg_server`, `msg_client`, and `resmgr_portpilot` exist and `file` identifies them as QNX binaries.

## Step 6 — Boot QNX 8.0 in QEMU

```sh
make -C qnx-demo image
```

This builds a QEMU image with `mkqnximage`, stages the demo binaries, boots it with user-mode networking (SSH forwarded to host port 2222 — no root or bridge needed), runs the on-target checks from Step 7 over SSH, and saves the evidence under `qnx-demo/evidence/`. Any failure stops the script with a nonzero status; check `evidence/qemu-x86_64.log` (serial console) and `evidence/target-run-x86_64.log` (check output).

*Checkpoint:* the script ends with "On-target checks passed." (No KVM? Software emulation works — slower, same result.)

## Step 7 — Run the ported service and the QNX demo

Step 6's script already ran these checks over SSH; this is what it did, for when you want to run them by hand. Log in while an image is booted (`ssh -p 2222 root@localhost`), then on the target:

```sh
/data/portpilot/msg_server &
/data/portpilot/msg_client        # HELLO, 2x ECHO, STATS, BYE — all verified
/data/portpilot/resmgr_portpilot &
cat /dev/portpilot                # counter=0 uptime=...
printf x > /dev/portpilot
cat /dev/portpilot                # counter=1
```

And the ported echo server from Step 4 (`scp` it over, or stage it into the image the same way as the demo binaries):

```sh
./echo-qnx 8080 &
printf 'hello qnx\n' | nc 127.0.0.1 8080
# server console prints "QNX echo heartbeat N" every 2 s — the pulse timer
# replacing the Linux timerfd, running on the same channel as the
# message-passing control interface.
```

*Checkpoint:* `msg_client` prints "all exchanges passed", the echo round-trips, heartbeats print, and the `/dev/portpilot` counter increments. You have ported a Linux service to QNX 8.0 and replaced its Linux event plumbing with native QNX mechanisms.

## Where to go next

- `docs/COMPATIBILITY_NOTES.md` — the reasoning behind each rule category.
- `python3 -m portpilot rules` — the full rule database; add your own rules to `portpilot/rules.json` (same schema, no code changes).
- Wire PortPilot into CI: `--fail-on blocker` exits 1, `--format json` feeds dashboards.
- QNX docs: SDP 8.0 System Architecture (message passing, scheduling), Writing a Resource Manager, io-sock User's Guide.
