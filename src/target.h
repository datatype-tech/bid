#ifndef BID_TARGET_H
#define BID_TARGET_H

#include <stdbool.h>

typedef enum {
    TARGET_NATIVE,
    TARGET_LINUX_X64,
    TARGET_LINUX_ARM64,
    TARGET_WINDOWS_X64,
    TARGET_MACOS_X64,
    TARGET_MACOS_ARM64,
    TARGET_WASM32
} TargetPlatform;

static inline bool target_linux(TargetPlatform target) {
    return target == TARGET_NATIVE || target == TARGET_LINUX_X64 || target == TARGET_LINUX_ARM64;
}

static inline bool target_macos(TargetPlatform target) {
    return target == TARGET_MACOS_X64 || target == TARGET_MACOS_ARM64;
}

bool parse_target(const char *name, TargetPlatform *target);
const char *target_triple(TargetPlatform target);

#endif
