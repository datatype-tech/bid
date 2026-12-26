#include "runtime.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct Test {
    const char *name;
    int32_t (*run)(void *);
    void *environment;
    struct Test *next;
} Test;

static Test *first;
static Test **tail = &first;
static int active;
static uint64_t passed;
static uint64_t failed;
static unsigned report_depth;

enum { MAX_REPORT_DEPTH = 64 };

static void reset_tests(void *unused) {
    (void)unused;
    first = NULL;
    tail = &first;
    active = 0;
    passed = failed = 0;
    report_depth = 0;
}

static void begin_tests(void) {
    if (active) return;
    bid_cleanup(reset_tests, NULL);
    active = 1;
}

void bid_test_register(const char *name, int32_t (*run)(void *), void *environment) {
    begin_tests();
    Test *test = bid_alloc(sizeof(*test));
    *test = (Test){name, run, environment, NULL};
    *tail = test;
    tail = &test->next;
}

void bid_test_assert(int32_t success, const char *name) {
    begin_tests();
    if (success) {
        passed++;
    } else {
        failed++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

int32_t bid_test_report(void) {
    /* A callback can register another batch and run it synchronously. Each
       callback re-enters Bid through a fresh ABI thunk, outside its caller's
       recursion counter. Bound simultaneous reports, not sequential ones. */
    if (report_depth >= MAX_REPORT_DEPTH) {
        fputs("bid: test report nesting limit exceeded\n", stderr);
        exit(1);
    }
    report_depth++;
    Test *tests = first;
    first = NULL;
    tail = &first;
    for (Test *test = tests; test; test = test->next) {
        bid_test_assert(test->run(test->environment), test->name);
    }
    report_depth--;
    printf("%" PRIu64 " passed, %" PRIu64 " failed\n", passed, failed);
    return failed ? 1 : 0;
}
