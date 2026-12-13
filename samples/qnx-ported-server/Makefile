CC = gcc
QCC ?= qcc
ARCH ?= x86_64
CFLAGS ?= -O2 -g
WARN = -std=c11 -Wall -Wextra -Werror

.PHONY: all host qnx check-arch clean
all: host
host: build/echo-host
qnx: check-arch build/$(ARCH)/echo-qnx

check-arch:
	@case "$(ARCH)" in x86_64|aarch64le) ;; *) echo "ARCH must be x86_64 or aarch64le" >&2; exit 2 ;; esac

build/echo-host: server.c ../common/echo.h control.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(LDFLAGS) -o $@ server.c $(LDLIBS)

build/$(ARCH)/echo-qnx: server.c ../common/echo.h control.h ../../qnx-demo/native_timer.h | check-arch
	mkdir -p $(@D)
	$(QCC) -Vgcc_nto$(ARCH) -D_QNX_SOURCE $(CPPFLAGS) $(CFLAGS) $(WARN) $(LDFLAGS) -o $@ server.c -lsocket $(LDLIBS)
clean:
	rm -rf build
