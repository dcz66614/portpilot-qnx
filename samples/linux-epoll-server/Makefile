CC = gcc
CFLAGS ?= -O2 -g
WARN = -std=c11 -Wall -Wextra -Werror

.PHONY: all host clean
all: host
host: build/echo-linux
build/echo-linux: server.c ../common/echo.h
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -pthread $(LDFLAGS) -o $@ server.c $(LDLIBS)
clean:
	rm -rf build
