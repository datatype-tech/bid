#include "runtime.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    pthread_t thread;
    int64_t (*run)(void *);
    void *environment;
    int64_t result;
    atomic_bool ready;
    int error;
    int joined;
} Task;

static void *execute(void *data) {
    Task *task = data;
    task->result = task->run(task->environment);
    bid_release_arena();
    atomic_store(&task->ready, 1);
    return NULL;
}

/* Only the parent can access the task handle. Join even when the user exits
   without waiting, before freeing captured values or disposing the JIT. */
static void join_task(void *data) {
    Task *task = data;
    if (task->joined || task->error) return;
    int error = pthread_join(task->thread, NULL);
    if (error) {
        fprintf(stderr, "bid: cannot join worker: %s\n", strerror(error));
        exit(1);
    }
    task->joined = 1;
}

void *bid_thread_spawn(int64_t (*run)(void *), void *environment) {
    bid_clear_error();
    Task *task = bid_alloc(sizeof(*task));
    task->run = run;
    task->environment = environment;
    atomic_init(&task->ready, 0);
    task->error = pthread_create(&task->thread, NULL, execute, task);
    if (task->error) {
        bid_fail("cannot start worker: %s", strerror(task->error));
    } else {
        bid_cleanup(join_task, task);
    }
    return task;
}

int32_t bid_thread_ready(void *handle) {
    Task *task = handle;
    return task->error || atomic_load(&task->ready);
}

int64_t bid_thread_join(void *handle) {
    Task *task = handle;
    bid_clear_error();
    if (task->error) {
        bid_fail("cannot start worker: %s", strerror(task->error));
        return 0;
    }
    join_task(task);
    return task->result;
}

typedef _Atomic int64_t AtomicNumber;

void *bid_atomic_create(int64_t initial) {
    AtomicNumber *number = bid_alloc(sizeof(*number));
    atomic_init(number, initial);
    return number;
}

int64_t bid_atomic_load(void *handle) {
    return atomic_load((AtomicNumber *)handle);
}

void bid_atomic_store(void *handle, int64_t value) {
    atomic_store((AtomicNumber *)handle, value);
}

int64_t bid_atomic_add(void *handle, int64_t delta) {
    return atomic_fetch_add((AtomicNumber *)handle, delta);
}

int64_t bid_atomic_exchange(void *handle, int64_t value) {
    return atomic_exchange((AtomicNumber *)handle, value);
}
