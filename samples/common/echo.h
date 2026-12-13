#ifndef PORTPILOT_ECHO_H
#define PORTPILOT_ECHO_H

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

enum { MAX_CLIENTS = 32, ECHO_BUFFER = 4096 };

struct client {
    int fd;
    size_t sent;
    size_t length;
    char data[ECHO_BUFFER];
};

static int nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int listen_on(int argc, char **argv)
{
    long port = 8080;
    if (argc == 2) {
        char *end;
        port = strtol(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || port < 0 || port > 65535) {
            errno = EINVAL;
            return -1;
        }
    } else if (argc != 1) {
        errno = EINVAL;
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int reuse = 1;
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons((unsigned short)port),
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK)
    };
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0 ||
        nonblocking(fd) < 0 ||
        bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
        listen(fd, MAX_CLIENTS) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static int announce(int fd)
{
    struct sockaddr_in address;
    socklen_t length = sizeof(address);
    if (getsockname(fd, (struct sockaddr *)&address, &length) < 0)
        return -1;
    printf("Listening on 127.0.0.1:%u\n", (unsigned)ntohs(address.sin_port));
    return fflush(stdout);
}

static bool retry_io(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

/* Each connection has one bounded buffer. Stop reading while writes are pending. */
static bool echo_step(struct client *client)
{
    if (client->sent == client->length) {
        ssize_t count = recv(client->fd, client->data, sizeof(client->data), 0);
        if (count <= 0)
            return count < 0 && retry_io();
        client->sent = 0;
        client->length = (size_t)count;
    }
    ssize_t count = send(client->fd, client->data + client->sent,
                         client->length - client->sent, 0);
    if (count < 0)
        return retry_io();
    client->sent += (size_t)count;
    return count > 0;
}

static int accept_peer(int listener, struct client clients[MAX_CLIENTS])
{
    int fd = accept(listener, NULL, NULL);
    if (fd < 0)
        return -1;
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        if (clients[i].fd < 0 && nonblocking(fd) == 0) {
            clients[i] = (struct client){.fd = fd};
            return i;
        }
    }
    close(fd);
    errno = EAGAIN;
    return -1;
}

static bool pending(const struct client *client)
{
    return client->sent < client->length;
}

static void close_client(struct client *client)
{
    close(client->fd);
    client->fd = -1;
}

#endif
