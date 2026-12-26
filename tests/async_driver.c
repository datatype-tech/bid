#include "net.h"
#include "runtime.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

void *bid_net_receive_async(void *socket, int64_t bytes);
void *bid_net_send_async(void *socket, const char *text);
int32_t bid_net_poll(void *handle);
int32_t bid_net_cancel(void *handle);
const char *bid_net_await_text(void *handle);
int32_t bid_net_await_sent(void *handle);
const char *bid_std_error(void);

#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "failed at %d\n", __LINE__); return 1; } } while (0)

/* A deterministic stream with two bytes of capacity and one-byte reads.
   Never block a test when a missing wakeup would deadlock a real socket. */
static char buffer[2];
static size_t used;
static int writes;
static int reads;

int __wrap_poll(struct pollfd *fds, nfds_t count, int timeout) {
    int ready = 0;
    for (nfds_t i = 0; i < count; i++) {
        if (fds[i].fd == 100 && used < sizeof(buffer)) fds[i].revents = POLLOUT;
        if (fds[i].fd == 101 && used) fds[i].revents = POLLIN;
        if (fds[i].revents) ready++;
    }
    if (!ready && timeout < 0) {
        errno = EDEADLK;
        return -1;
    }
    return ready;
}

ssize_t __wrap_send(int fd, const void *data, size_t n, int flags) {
    if (fd != 100 || !(flags & MSG_DONTWAIT)) return -1;
    if (n > sizeof(buffer) - used) n = sizeof(buffer) - used;
    memcpy(buffer + used, data, n);
    used += n;
    writes++;
    return (ssize_t)n;
}

ssize_t __wrap_recv(int fd, void *data, size_t n, int flags) {
    if (fd != 101 || !used || !n || !(flags & MSG_DONTWAIT)) return -1;
    memcpy(data, buffer, 1);
    memmove(buffer, buffer + 1, --used);
    reads++;
    return 1;
}

/* Optimized glibc builds may route calls through checked entry points. */
int __wrap___poll_chk(struct pollfd *fds, nfds_t count, int timeout, size_t capacity) {
    if (count > capacity / sizeof(*fds)) return -1;
    return __wrap_poll(fds, count, timeout);
}

ssize_t __wrap___recv_chk(int fd, void *data, size_t n, size_t capacity, int flags) {
    if (n > capacity) return -1;
    return __wrap_recv(fd, data, n, flags);
}

int main(void) {
    Socket from = {.fd = 100}, to = {.fd = 101};
    void *read = bid_net_receive_async(&to, 6);
    void *write = bid_net_send_async(&from, "你好");
    CHECK(!reads && !writes);
    CHECK(!bid_net_poll(read));
    void *second = bid_net_receive_async(&to, 1);
    CHECK(!*bid_net_await_text(second) && strstr(bid_std_error(), "pending"));
    CHECK(!bid_net_poll(write));
    CHECK(!strcmp(bid_net_await_text(read), "你好"));
    CHECK(bid_net_await_sent(write) && writes > 1 && reads == 6);
    CHECK(!bid_net_await_sent(write) && *bid_std_error());
    read = bid_net_receive_async(&to, 6);
    CHECK(!bid_net_poll(read) && bid_net_cancel(read));
    CHECK(!*bid_net_await_text(read) && strstr(bid_std_error(), "cancelled"));
    read = bid_net_receive_async(&to, 6);
    CHECK(!bid_net_poll(read));
    to.fd = -1;
    CHECK(!*bid_net_await_text(read) && strstr(bid_std_error(), "closed"));
    Socket sockets[3] = {{.fd = 101}, {.fd = 101}, {.fd = 101}};
    void *tasks[3];
    for (int i = 0; i < 3; i++) {
        tasks[i] = bid_net_receive_async(&sockets[i], 1);
        CHECK(!bid_net_poll(tasks[i]));
    }
    CHECK(bid_net_cancel(tasks[1]));
    CHECK(bid_net_cancel(tasks[0]));
    CHECK(bid_net_cancel(tasks[2]));
    read = bid_net_receive_async(&sockets[1], 1);
    CHECK(!bid_net_poll(read) && bid_net_cancel(read));
    bid_release_arena();
    return 0;
}
