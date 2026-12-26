#ifndef BID_NET_H
#define BID_NET_H

#include <stdbool.h>

typedef struct {
    int fd;
    bool listening;
    bool reading;
    bool writing;
} Socket;

Socket *bid_new_socket(int fd, bool listening);

#endif
