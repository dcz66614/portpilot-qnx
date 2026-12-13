#!/bin/sh
# PortPilot demo: scan the Linux sample, scan the ported sample, run the
# QNX demo protocol tests. Designed to be screen-recorded as-is.
set -eu
cd "$(dirname "$0")/.."

echo "=== 1. Scan the Linux epoll server (the 'before') ==="
python3 -m portpilot scan samples/linux-epoll-server || true

echo
echo "=== 2. Same scan as a Markdown porting checklist ==="
python3 -m portpilot scan samples/linux-epoll-server --format md | head -30

echo
echo "=== 3. Scan the QNX-ported server (the 'after') ==="
python3 -m portpilot scan samples/qnx-ported-server --fail-on blocker
echo "No blockers: the ported server is QNX-ready."

echo
echo "=== 4. Generate a QNX CMake toolchain file ==="
python3 -m portpilot scan samples/qnx-ported-server --toolchain cmake >/dev/null
head -12 qnx-toolchain.cmake
rm -f qnx-toolchain.cmake

echo
echo "=== 5. QNX demo protocol tests (host) ==="
make -C qnx-demo test

echo
echo "Demo complete. On QNX: source ~/qnx800/qnxsdp-env.sh && make -C qnx-demo image"
