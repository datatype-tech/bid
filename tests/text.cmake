string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/text-${suffix}")
file(MAKE_DIRECTORY "${work}")
set(SOURCE "${CMAKE_CURRENT_LIST_DIR}/text.bid")
set(OUTPUT "${work}/native")
set(STATUS 0)
set(EXPECTED [=[hello, world
{"名":[true,-12,1.20e+3,null,"😀"],"x":"a\u0000b"}
{"key":"新","list":[null,2.5,42,false]}
]=])
include("${CMAKE_CURRENT_LIST_DIR}/run_program.cmake")

file(WRITE "${work}/limits.bid" [=[
var std = import("std");
var json = std.json;
var main() => {
    for (var token in ["-9223372036854775808", "9223372036854775807"]) {
        var n = json.parse(token).integer();
        if (!std.ok()) print("range\n");
        else {
            if (json.from_number(n).encode() != token) return 1;
            if ("x".slice(n, n) != "" || std.ok()) return 2;
            if ("x".repeat(n) != "" || std.ok()) return 3;
            json.array().at(n);
            if (std.ok()) return 4;
            print("{num}\n", n);
        }
    }
    return 0;
}
]=])
assert_execution("${BID};run;${work}/limits.bid" 0 "range\nrange\n")
assert_execution("${BID};run;--num64;${work}/limits.bid" 0 "-9223372036854775808\n9223372036854775807\n")

function(reject expression pattern)
    file(WRITE "${work}/error.bid" "var main() => { ${expression}; }")
    execute_process(COMMAND "${BID}" check "${work}/error.bid" RESULT_VARIABLE status
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 5)
    if(NOT "${status}" STREQUAL "1" OR NOT err MATCHES "${pattern}")
        message(FATAL_ERROR "${expression} should fail with ${pattern}, got ${status}: ${err}")
    endif()
endfunction()

reject([=["x".replace("x")]=] "expects 2 arguments")
reject([=["x".slice(0, true)]=] "expects num")
reject([=[import("std.string").from_codepoint("a")]=] "expects num")
reject([=[import("std.json").encode("x")]=] "expects json")
reject([=[import("std.json").parse("null").get(1)]=] "expects str")
file(REMOVE_RECURSE "${work}")
