#include "target.h"

#include <string.h>

bool parse_target(const char *name, TargetPlatform *target) {
    static const struct {
        const char *name;
        TargetPlatform platform;
    } targets[] = {
        {"native", TARGET_NATIVE}, {"linux", TARGET_NATIVE},
        {"linux-x64", TARGET_LINUX_X64}, {"linux-arm64", TARGET_LINUX_ARM64},
        {"windows", TARGET_WINDOWS_X64}, {"windows-x64", TARGET_WINDOWS_X64},
        {"mac", TARGET_MACOS_ARM64}, {"macos", TARGET_MACOS_ARM64},
        {"macos-arm64", TARGET_MACOS_ARM64}, {"macos-x64", TARGET_MACOS_X64},
        {"wasm", TARGET_WASM32}, {"wasm32", TARGET_WASM32}, {"wasm32-wasi", TARGET_WASM32}
    };
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        if (strcmp(name, targets[i].name)) continue;
        *target = targets[i].platform;
        /* Explicitly targeting the Linux host keeps its runtime and cache. */
#if defined(__linux__) && defined(__x86_64__)
        if (*target == TARGET_LINUX_X64) *target = TARGET_NATIVE;
#elif defined(__linux__) && defined(__aarch64__)
        if (*target == TARGET_LINUX_ARM64) *target = TARGET_NATIVE;
#endif
        return true;
    }
    return false;
}

const char *target_triple(TargetPlatform target) {
    switch (target) {
        case TARGET_NATIVE: return NULL;
        case TARGET_LINUX_X64: return "x86_64-unknown-linux-gnu";
        case TARGET_LINUX_ARM64: return "aarch64-unknown-linux-gnu";
        case TARGET_WINDOWS_X64: return "x86_64-w64-windows-gnu";
        case TARGET_MACOS_X64: return "x86_64-apple-macosx11.0.0";
        case TARGET_MACOS_ARM64: return "arm64-apple-macosx11.0.0";
        case TARGET_WASM32: return "wasm32-unknown-wasi";
    }
    return NULL;
}
