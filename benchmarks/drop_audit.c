#include <stdio.h>
#include <stdlib.h>

void *__real_bid_local_collection(void **slot);
void *__real_bid_range_snapshot(void **slot, void *source);
void __real_bid_drop_collection(void *value);
static unsigned created, dropped, resets;

static void verify(void) {
    fprintf(stderr, "created=%u dropped=%u reused=%u\n", created, dropped, resets);
    if (!created || created != dropped || !resets) abort();
}

static void track(void **slot) {
    if (!created && atexit(verify)) abort();
    if (!*slot) created++;
    else resets++;
}

void *__wrap_bid_range_snapshot(void **slot, void *source) {
    track(slot);
    return __real_bid_range_snapshot(slot, source);
}

void *__wrap_bid_local_collection(void **slot) {
    track(slot);
    return __real_bid_local_collection(slot);
}

void __wrap_bid_drop_collection(void *value) {
    if (value) dropped++;
    __real_bid_drop_collection(value);
}
