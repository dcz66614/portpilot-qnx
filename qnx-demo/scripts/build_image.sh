#!/bin/sh
# Build a QNX 8.0 QEMU image containing the PortPilot demo, boot it with
# user-mode networking (SSH forwarded to host port 2222, no root/bridge
# needed), run the message-passing demo and the resource manager check
# over SSH, and save the evidence under evidence/.
#
# Prerequisites: QNX SDP 8.0 installed and qnxsdp-env.sh sourced,
# qemu-system-x86_64 on PATH, an SSH key at ~/.ssh/id_ed25519, and the
# demo binaries built (make qnx ARCH=<arch>).
#
# Any failure aborts the script with a nonzero status; nothing is
# suppressed. The QEMU invocation below mirrors the "QEMU Command:" line
# mkqnximage prints for the installed SDP version, with an explicit
# hostfwd rule added for SSH.
set -eu

ARCH="${1:-x86_64}"
case "$ARCH" in
  x86_64|aarch64le) ;;
  *) echo "ARCH must be x86_64 or aarch64le" >&2; exit 2 ;;
esac

if [ -z "${QNX_HOST:-}" ] || ! command -v mkqnximage >/dev/null 2>&1; then
  echo "QNX SDP 8.0 not found. Install it via QNX Everywhere, then:" >&2
  echo "  source ~/qnx800/qnxsdp-env.sh && ./scripts/build_image.sh $ARCH" >&2
  exit 1
fi
if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  echo "qemu-system-x86_64 not found (apt install qemu-system-x86)" >&2
  exit 1
fi
if [ ! -f "$HOME/.ssh/id_ed25519.pub" ]; then
  echo "No SSH key at ~/.ssh/id_ed25519.pub; create one with ssh-keygen -t ed25519" >&2
  exit 1
fi

HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
for bin in msg_server msg_client resmgr_portpilot; do
  if [ ! -x "$HERE/build/$ARCH/$bin" ]; then
    echo "Missing $HERE/build/$ARCH/$bin — run: make qnx ARCH=$ARCH" >&2
    exit 1
  fi
done

IMG="$HERE/build/image-$ARCH"
mkdir -p "$IMG" "$HERE/evidence"
cd "$IMG"

if [ ! -d output ]; then
  mkqnximage --type=qemu --arch="$ARCH" --ssh-ident="$HOME/.ssh/id_ed25519.pub" --build \
    > "$HERE/evidence/mkqnximage-$ARCH.log" 2>&1
fi

# Stage demo binaries into the image data partition layout used by
# mkqnximage (local/ overlay), then rebuild the image with them included.
mkdir -p local/data/portpilot
cp "$HERE/build/$ARCH/msg_server" "$HERE/build/$ARCH/msg_client" \
   "$HERE/build/$ARCH/resmgr_portpilot" local/data/portpilot/
# mkqnximage only picks up local/data files listed in the data snippet.
if ! grep -q "portpilot/msg_server" local/snippets/data_files.custom; then
  cat >> local/snippets/data_files.custom <<'EOF'
[uid=0 gid=0 dperms=755 type=dir] portpilot
[uid=0 gid=0 perms=755] portpilot/msg_server=local/data/portpilot/msg_server
[uid=0 gid=0 perms=755] portpilot/msg_client=local/data/portpilot/msg_client
[uid=0 gid=0 perms=755] portpilot/resmgr_portpilot=local/data/portpilot/resmgr_portpilot
EOF
fi
mkqnximage --build >> "$HERE/evidence/mkqnximage-$ARCH.log" 2>&1

DISK="output/disk-qemu.vmdk"
if [ ! -f "$DISK" ]; then
  echo "Expected disk image $IMG/$DISK not found; see evidence/mkqnximage-$ARCH.log" >&2
  exit 1
fi

QEMU_LOG="$HERE/evidence/qemu-$ARCH.log"
QEMU_PID="$IMG/qemu.pid"
cleanup() {
  if [ -f "$QEMU_PID" ]; then
    kill "$(cat "$QEMU_PID")" 2>/dev/null || true
    rm -f "$QEMU_PID"
  fi
}
trap cleanup EXIT INT TERM

echo "Booting QNX image (SSH on localhost:2222, log: $QEMU_LOG)"
# Boot the IFS directly (same invocation as mkqnximage's runimage):
# BIOS disk boot stalls under TCG emulation, -kernel multiboot does not.
qemu-system-x86_64 -m 1024 -smp 2 --cpu max \
  -kernel output/ifs.bin \
  -drive "file=$DISK,if=ide,id=drv0" \
  -netdev "user,id=net0,hostfwd=tcp::2222-:22" \
  -device "virtio-net-pci,netdev=net0" \
  -serial "file:$QEMU_LOG" -display none \
  -daemonize -pidfile "$QEMU_PID"

SSH="ssh -p 2222 -i $HOME/.ssh/id_ed25519 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=5 root@localhost"
echo "Waiting for SSH..."
attempt=0
until $SSH true 2>/dev/null; do
  attempt=$((attempt + 1))
  if [ "$attempt" -ge 24 ]; then
    echo "SSH did not come up within 120s; see $QEMU_LOG" >&2
    exit 1
  fi
  sleep 5
done

RUN_LOG="$HERE/evidence/target-run-$ARCH.log"
{
  echo "== msg_server + msg_client =="
  $SSH '/data/portpilot/msg_server > /tmp/msg_server.log 2>&1 &'
  sleep 2
  $SSH '/data/portpilot/msg_client'
  echo "== resmgr check =="
  $SSH '/data/portpilot/resmgr_portpilot > /tmp/resmgr.log 2>&1 &'
  sleep 2
  $SSH 'cat /dev/portpilot'
  $SSH 'printf x > /dev/portpilot; cat /dev/portpilot'
  echo "== server log =="
  $SSH 'cat /tmp/msg_server.log'
} > "$RUN_LOG" 2>&1

echo "On-target checks passed. Evidence:"
echo "  $RUN_LOG"
echo "  $QEMU_LOG"
