CC = gcc
QCC ?= qcc
ARCH ?= x86_64
CFLAGS ?= -O2 -g
WARN = -std=c11 -Wall -Wextra -Werror

HOST_BINS = build/host/test_proto build/host/msg_server build/host/msg_client build/host/resmgr_portpilot
QNX_BINS = build/$(ARCH)/msg_server build/$(ARCH)/msg_client build/$(ARCH)/resmgr_portpilot

.PHONY: all host test qnx image clean check-arch
all: host

host: $(HOST_BINS)

test: build/host/test_proto
	./build/host/test_proto

qnx: check-arch $(QNX_BINS)

check-arch:
	@case "$(ARCH)" in x86_64|aarch64le) ;; *) echo "ARCH must be x86_64 or aarch64le" >&2; exit 2 ;; esac

build/host/test_proto: tests/test_proto.c proto.c proto.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -o $@ tests/test_proto.c proto.c

build/host/%: %.c proto.c proto.h native_timer.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -o $@ $< proto.c

build/$(ARCH)/%: %.c proto.c proto.h native_timer.h | check-arch
	mkdir -p $(@D)
	$(QCC) -Vgcc_nto$(ARCH) -D_QNX_SOURCE $(CPPFLAGS) $(CFLAGS) $(WARN) -o $@ $< proto.c

# Build a QEMU image with the demo binaries and run the on-target check.
# Requires SDP 8.0: source ~/qnx800/qnxsdp-env.sh first.
image: qnx
	./scripts/build_image.sh $(ARCH)

clean:
	rm -rf build
