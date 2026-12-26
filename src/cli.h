#ifndef BID_CLI_H
#define BID_CLI_H

#include "target.h"

#include <stdbool.h>
#include <stddef.h>

enum { MAX_LINK_INPUTS = 128 };

typedef enum {
    CMD_INIT, CMD_CHECK, CMD_RUN, CMD_BUILD, CMD_IR, CMD_OBJ, CMD_BC, CMD_EVAL, CMD_DEPS
} Command;

typedef struct {
    Command command;
    const char *input;
    const char *output;
    const char *root;
    char optimization;
    int argc;
    char **argv;
    bool wide;
    bool narrow;
    bool quiet;
    bool library;
    bool incremental;
    bool cxx;
    TargetPlatform target;
    bool shared;
    size_t bitcode_count;
    const char *bitcode[MAX_LINK_INPUTS];
    size_t link_count;
    const char *links[MAX_LINK_INPUTS];
    bool no_cache;
    bool cache_info;
} Options;

/* -1 starts the driver. Otherwise the result is the CLI exit status. */
int parse_options(Options *options, int argc, char **argv);
int run_driver(const Options *options);

#endif
