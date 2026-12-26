string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/platform ${suffix}")
file(MAKE_DIRECTORY "${work}")
set(ENV{BID_ENV_TEST} "hello, Bid!")
unset(ENV{BID_NO_ENV_TEST})
file(WRITE "${work}/input" "你好🙂\r\n")
string(ASCII 255 invalid)
file(WRITE "${work}/invalid" "${invalid}")
set(source "${CMAKE_CURRENT_LIST_DIR}/platform.bid")
function(check_program)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" INPUT_FILE "${work}/input"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 15)
    if(NOT "${result}" STREQUAL "0" OR NOT "${out}" STREQUAL "ab" OR NOT "${err}" STREQUAL "cd")
        message(FATAL_ERROR "platform.bid (${ARGN}) returned ${result}, stdout '${out}', stderr '${err}'")
    endif()
endfunction()

check_program("${BID}" run --no-cache "${source}" -- --flag "a b")
check_program("${BID}" run --no-cache --num64 -O3 "${source}" -- --flag "a b")
execute_process(COMMAND "${BID}" build -O2 --no-cache "${source}" -o "${work}/app"
    RESULT_VARIABLE result ERROR_VARIABLE err TIMEOUT 15)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "platform AOT build failed: ${err}")
endif()
check_program("${work}/app" --flag "a b")

file(WRITE "${work}/limits.bid" [=[
var std = import("std");
var main() => {
    if (std.process.arg(4294967296) != "" || std.ok()) return 1;
    var invalid = std.net.listen("127.0.0.1", 4294967296);
    if (std.ok() || std.net.close(invalid)) return 2;
    if (std.random.secure_hex(4294967296) != "" || std.ok()) return 3;
    std.random.seed(-9223372036854775808);
    for (!32) {
        var n = std.random.range(-9223372036854775808, 9223372036854775807);
        if (!std.ok() || n == 9223372036854775807) return 4;
        if (std.random.range(4294967296, 4294967297) != 4294967296) return 5;
    }
    return 0;
}
]=])
execute_process(COMMAND "${BID}" run --num64 --no-cache "${work}/limits.bid"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
if(NOT "${result}" STREQUAL "0" OR NOT "${out}${err}" STREQUAL "")
    message(FATAL_ERROR "wide platform limits: ${result} ${out}${err}")
endif()

function(reject expr)
    file(WRITE "${work}/bad.bid" "var std = import(\"std\"); var main() => { ${expr}; }\n")
    execute_process(COMMAND "${BID}" check "${work}/bad.bid" RESULT_VARIABLE result
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 5)
    if(NOT "${result}" STREQUAL "1" OR NOT "${out}" STREQUAL "" OR NOT err MATCHES "error: .*expects")
        message(FATAL_ERROR "expected a type error for ${expr}, got ${result} ${out}${err}")
    endif()
endfunction()

reject("std.net.send(std.io.stdout(), \"text\")")
reject("std.process.run(\"false\", std.collections.numbers())")
reject("std.fs.mkdir(true)")
reject("std.path.join(\"a\")")
reject("std.time.sleep(\"0\")")
reject("std.random.range(1, false)")
reject("std.random.secure_hex(1.5)")
file(REMOVE_RECURSE "${work}")
