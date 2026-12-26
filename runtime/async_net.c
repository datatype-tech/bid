#define _GNU_SOURCE
#include "net.h"
#include "runtime.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef enum { CONNECT, ACCEPT, SEND, RECEIVE } Operation;
typedef enum { NEW, PENDING, READY, CONSUMED } State;

typedef struct Future {
    Operation op;
    State state;
    Socket *socket;
    Socket *result;
    int fd; /* Owned only during connect. Other operations borrow socket. */
    const char *text;
    int64_t amount;
    size_t offset;
    char *buffer;
    const char *error;
    struct Future *next;
    struct Future **link;
} Future;

static _Thread_local Future *pending;
static _Thread_local bool registered;

static void release(void *data) {
    Future *f = data;
    if (f->fd >= 0) close(f->fd);
    f->fd = -1;
    free(f->buffer);
    f->buffer = NULL;
}

static void reset_queue(void *unused) {
    (void)unused;
    pending = NULL;
    registered = false;
}

static Future *future(Operation op, Socket *socket, const char *text, int64_t amount) {
    bid_clear_error();
    Future *f = bid_alloc(sizeof(*f));
    *f = (Future){.op = op, .fd = -1, .socket = socket, .text = text, .amount = amount};
    bid_cleanup(release, f);
    return f;
}

void *bid_net_connect_async(const char *host, int64_t port) {
    return future(CONNECT, NULL, host, port);
}

void *bid_net_accept_async(void *socket) {
    return future(ACCEPT, socket, NULL, 0);
}

void *bid_net_receive_async(void *socket, int64_t bytes) {
    return future(RECEIVE, socket, "", bytes);
}

void *bid_net_send_async(void *socket, const char *text) {
    return future(SEND, socket, text, (int64_t)strlen(text));
}

static void complete(Future *f, const char *error) {
    if (f->link) {
        *f->link = f->next;
        if (f->next) f->next->link = f->link;
        f->link = NULL;
        if (f->op == SEND) f->socket->writing = false;
        else if (f->op != CONNECT) f->socket->reading = false;
    }
    f->state = READY;
    f->error = error;
    release(f);
}

static void failed(Future *f) {
    const char *message = strerror(errno);
    complete(f, bid_copy(message, strlen(message)));
}

static void connected(Future *f) {
    if (fcntl(f->fd, F_SETFL, 0) < 0) {
        failed(f);
        return;
    }
    f->result = bid_new_socket(f->fd, false);
    f->fd = -1;
    complete(f, NULL);
}

/* Numeric addresses keep name resolution off the event loop. */
static void connect_start(Future *f) {
    if (f->amount <= 0 || f->amount > 65535) {
        complete(f, "invalid TCP port");
        return;
    }
    uint16_t port = htons((uint16_t)f->amount);
    struct sockaddr_in v4 = {.sin_family = AF_INET, .sin_port = port};
    struct sockaddr_in6 v6 = {.sin6_family = AF_INET6, .sin6_port = port};
    struct sockaddr *addr;
    socklen_t size;
    if (inet_pton(AF_INET, f->text, &v4.sin_addr) == 1) {
        addr = (struct sockaddr *)&v4;
        size = sizeof(v4);
    } else if (inet_pton(AF_INET6, f->text, &v6.sin6_addr) == 1) {
        addr = (struct sockaddr *)&v6;
        size = sizeof(v6);
    } else {
        complete(f, "async connect requires an IPv4 or IPv6 address");
        return;
    }
    f->fd = socket(addr->sa_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (f->fd < 0) failed(f);
    else if (!connect(f->fd, addr, size)) connected(f);
    else if (errno != EINPROGRESS) failed(f);
}

static void start(Future *f) {
    f->state = PENDING;
    if (f->op == CONNECT) {
        connect_start(f);
    } else if (!f->socket || f->socket->fd < 0) {
        complete(f, "invalid or closed socket");
    } else if (f->socket->listening != (f->op == ACCEPT)) {
        complete(f, "incorrect socket mode");
    } else if (f->op == SEND ? f->socket->writing : f->socket->reading) {
        complete(f, "another operation is pending in this direction");
    } else if (f->op == RECEIVE && (f->amount < 0 || f->amount > 16777216)) {
        complete(f, "receive size must be between 0 and 16777216 bytes");
    } else if (f->op != ACCEPT && !f->amount) {
        complete(f, NULL);
    } else if (f->op == RECEIVE) {
        f->buffer = malloc((size_t)f->amount + 1);
        if (!f->buffer) failed(f);
    }
    if (f->state != PENDING) return;
    if (f->op == SEND) f->socket->writing = true;
    else if (f->op != CONNECT) f->socket->reading = true;
    if (!registered) {
        bid_cleanup(reset_queue, NULL);
        registered = true;
    }
    if (pending) pending->link = &f->next;
    f->link = &pending;
    f->next = pending;
    pending = f;
}

static void accept_one(Future *f, int fd) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        failed(f);
        return;
    }
    int client = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
    int saved = errno;
    if (fcntl(fd, F_SETFL, flags) < 0) {
        if (client >= 0) close(client);
        failed(f);
    } else if (client >= 0) {
        f->result = bid_new_socket(client, false);
        complete(f, NULL);
    } else if (saved != EAGAIN && saved != EINTR) {
        errno = saved;
        failed(f);
    }
}

/* One nonblocking operation per wakeup keeps a large transfer fair. */
static void advance_future(Future *f, int fd) {
    if (f->op == CONNECT) {
        int error = 0;
        socklen_t length = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0) failed(f);
        else if (error) {
            errno = error;
            failed(f);
        } else connected(f);
        return;
    }
    if (f->op == ACCEPT) {
        accept_one(f, fd);
        return;
    }
    size_t left = (size_t)f->amount - f->offset;
    ssize_t n = f->op == SEND
        ? send(fd, f->text + f->offset, left, MSG_NOSIGNAL | MSG_DONTWAIT)
        : recv(fd, f->buffer + f->offset, left, MSG_DONTWAIT);
    if (n < 0) {
        if (errno != EAGAIN && errno != EINTR) failed(f);
        return;
    }
    f->offset += (size_t)n;
    if (n && (size_t)n < left) return;
    if (f->op == RECEIVE) {
        f->buffer[f->offset] = 0;
        if (memchr(f->buffer, 0, f->offset) || !bid_utf8(f->buffer)) {
            complete(f, "expected UTF-8 text without NUL bytes");
            return;
        }
        f->text = bid_copy(f->buffer, f->offset);
    }
    complete(f, f->op == SEND && !n ? "socket closed while sending" : NULL);
}

static struct pollfd descriptor(Future *f) {
    int fd = f->op == CONNECT ? f->fd : f->socket->fd;
    short events = f->op == CONNECT || f->op == SEND ? POLLOUT : POLLIN;
    return (struct pollfd){.fd = fd, .events = events};
}

/* A nonblocking probe needs just its own descriptor. Waiting drives the
   entire queue. Completion unlinks in constant time and preserves next. */
static void drive(Future *target, bool wait) {
    if (target->state == NEW) start(target);
    if (target->state != PENDING) return;
    if (!wait) {
        struct pollfd fd = descriptor(target);
        if (fd.fd < 0) {
            complete(target, "socket closed during async operation");
            return;
        }
        int ready;
        do {
            ready = poll(&fd, 1, 0);
        } while (ready < 0 && errno == EINTR);
        if (ready < 0) failed(target);
        else if (ready) advance_future(target, fd.fd);
        return;
    }
    size_t count = 0;
    for (Future *f = pending; f; f = f->next) count++;
    struct pollfd *fds = calloc(count, sizeof(*fds));
    if (!fds) {
        failed(target);
        return;
    }
    while (target->state == PENDING) {
        size_t i = 0;
        for (Future *f = pending; f; f = f->next) {
            struct pollfd fd = descriptor(f);
            if (fd.fd < 0) complete(f, "socket closed during async operation");
            else fds[i++] = fd;
        }
        if (target->state != PENDING) break;
        if (poll(fds, i, -1) < 0) {
            if (errno == EINTR) continue;
            failed(target);
            break;
        }
        i = 0;
        for (Future *f = pending; f; f = f->next, i++) {
            if (fds[i].revents) advance_future(f, fds[i].fd);
        }
    }
    free(fds);
}

int32_t bid_net_poll(void *handle) {
    Future *f = handle;
    bid_clear_error();
    if (f->state == CONSUMED) {
        bid_fail("future already consumed");
        return 0;
    }
    drive(f, false);
    return f->state == READY;
}

int32_t bid_net_cancel(void *handle) {
    Future *f = handle;
    bid_clear_error();
    if (f->state == READY || f->state == CONSUMED) return 0;
    complete(f, "future cancelled");
    return 1;
}

static bool await_result(Future *f) {
    bid_clear_error();
    if (f->state == CONSUMED) {
        bid_fail("future already consumed");
        return false;
    }
    drive(f, true);
    f->state = CONSUMED;
    if (f->error) bid_fail("async network: %s", f->error);
    return !f->error;
}

void *bid_net_await_socket(void *handle) {
    Future *f = handle;
    return await_result(f) ? f->result : NULL;
}

const char *bid_net_await_text(void *handle) {
    Future *f = handle;
    return await_result(f) ? f->text : "";
}

int32_t bid_net_await_sent(void *handle) {
    return await_result(handle);
}
