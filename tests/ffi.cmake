string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/ffi ${suffix}")
file(MAKE_DIRECTORY "${work}")
file(WRITE "${work}/fixture.c" [=[
#include <stdint.h>
#include <stddef.h>
#include <string.h>
int32_t next_value(void) {
    static int32_t n = 40;
    return ++n;
}
int32_t match(int32_t x) { return x == -41 ? 42 : 0; }
int32_t greeting(const char *text) { return !strcmp(text, "你好"); }
size_t too_big(const char *text) { (void)text; return (size_t)INT32_MAX + 1; }
]=])
execute_process(COMMAND cc -std=c17 -Wall -Wextra -Wpedantic -fPIC -shared fixture.c -o "local fixture.so"
    WORKING_DIRECTORY "${work}" RESULT_VARIABLE result ERROR_VARIABLE err TIMEOUT 15)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "cannot compile native fixture: ${err}")
endif()

# The runtime math call also links libm into the executable on hosts where
# the C compiler cannot print the path of the Linux shared object.
execute_process(COMMAND cc -print-file-name=libm.so.6 OUTPUT_VARIABLE libm
    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET TIMEOUT 5)
if(NOT IS_ABSOLUTE "${libm}" OR NOT EXISTS "${libm}")
    set(libm "process")
endif()

file(WRITE "${work}/main.bid" [=[
var ffi = import("std.ffi");
var std = import("std");
var main() => {
    var lib = ffi.open("./local fixture.so");
    if (!std.ok() || !ffi.has(lib, "match")) return 1;
    if (lib.call_i32("match", -41) != 42 || lib.call_text("greeting", "你好") != 1) return 2;
    if (lib.call_i32_0("next_value") != 41) return 3;
    if (lib.has("missing") || std.ok() || !std.error().contains("dlsym")) return 4;
    if (lib.call_i32_0("missing") != 0 || std.ok()) return 5;
    if (lib.call_size("too_big", "") != 0 || std.ok()) return 6;
    if (lib.has("") || std.ok()) return 7;
    var second = ffi.open("./local fixture.so");
    var alias = lib;
    if (!lib.close() || alias.has("match") || std.ok() || alias.close()) return 8;
    if (second.call_i32_0("next_value") != 42 || !std.ok()) return 9;
    var current = ffi.process();
    if (ffi.call_size(current, "strlen", "你😀") != 7 || !std.ok()) return 10;
    var path = std.process.arg(1);
    var math = path == "process" ? current : ffi.open(path);
    if (!std.ok() || math.call_double("sqrt", 9.0) != 3.0) return 11;
    if (math.call_double2("pow", 2.0, 3.0) != std.math.pow(2.0, 3.0)) return 12;
    if (!ffi.close(current)) return 13;
    ffi.open("libm.so.6");
    if (std.ok()) return 14;
    var missing = ffi.open("./missing.so");
    if (std.ok() || !std.error().contains("dlopen")) return 15;
    if (missing.call_i32("match", 42) != 0 || std.ok() || missing.close()) return 16;
    return 0;
}
]=])

function(run_ok)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" RESULT_VARIABLE status
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 15)
    if(NOT "${status}" STREQUAL "0" OR NOT "${out}${err}" STREQUAL "")
        message(FATAL_ERROR "${ARGN} returned ${status}\n${out}${err}")
    endif()
endfunction()

run_ok("${BID}" run --no-cache main.bid -- "${libm}")
run_ok("${BID}" build -q -O2 --num64 main.bid -o app)
run_ok("${work}/app" "${libm}")
file(WRITE "${work}/wide.bid" [=[
var std = import("std");
var main() => {
    var lib = std.ffi.open("./local fixture.so");
    if (!std.ok()) return 1;
    lib.call_i32("match", 4294967255);
    return std.ok() ? 2 : 0;
}
]=])
run_ok("${BID}" run --num64 wide.bid)

function(reject expression)
    set(pattern "expects")
    if(ARGC GREATER 1)
        set(pattern "${ARGV1}")
    endif()
    file(WRITE "${work}/bad.bid" "var ffi = import(\"std.ffi\"); var main() => { ${expression}; }")
    execute_process(COMMAND "${BID}" check bad.bid WORKING_DIRECTORY "${work}"
        RESULT_VARIABLE status ERROR_VARIABLE err TIMEOUT 5)
    if(NOT "${status}" STREQUAL "1" OR NOT err MATCHES "error: .*${pattern}")
        message(FATAL_ERROR "expected '${pattern}' in ${expression}\n${err}")
    endif()
endfunction()

reject([=[ffi.open(0)]=])
reject([=[ffi.process().call_double("sqrt", "text")]=])
reject([=[ffi.call_i32(import("std.io").stdin(), "match", -41)]=])
reject([=[ffi.process().call_double2("pow", 3.0)]=])
reject([=[import("std.thread").spawn(() => ffi.process().call_size("strlen", "x"))]=]
    "worker cannot call std.ffi")
file(REMOVE_RECURSE "${work}")
