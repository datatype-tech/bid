/* Isolate the cost of registering pending reads and cancelling them.
   Simulate a poll backend with no ready descriptors, without network traffic. */
#include "net.h"
#include "runtime.h"

#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

void *bid_net_receive_async(void *socket, int64_t bytes);
int32_t bid_net_poll(void *handle);
int32_t bid_net_cancel(void *handle);

static uint64_t inspected;

int __wrap_poll(struct pollfd *fds, nfds_t count, int timeout) {
    (void)fds;
    if (timeout != 0) abort();
    inspected += count;
    return 0;
}

int __wrap___poll_chk(struct pollfd *fds, nfds_t count, int timeout, size_t capacity) {
    if (count > capacity / sizeof(*fds)) abort();
    return __wrap_poll(fds, count, timeout);
}

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    long n = strtol(argv[1], NULL, 10);
    if (n < 1 || n > 32768) return 1;
    Socket *sockets = calloc((size_t)n, sizeof(*sockets));
    void **reads = calloc((size_t)n, sizeof(*reads));
    if (!sockets || !reads) return 1;
    for (long i = 0; i < n; i++) {
        sockets[i].fd = (int)i + 10;
        reads[i] = bid_net_receive_async(&sockets[i], 1);
        if (bid_net_poll(reads[i])) return 2;
    }
    for (long i = 0; i < n; i++) {
        if (!bid_net_cancel(reads[i])) return 3;
    }
    printf("%llu\n", (unsigned long long)inspected);
    bid_release_arena();
    free(reads);
    free(sockets);
    return 0;
}
