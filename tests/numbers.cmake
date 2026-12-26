string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/numbers-${suffix}")
file(MAKE_DIRECTORY "${work}")
set(source "${work}/numbers.bid")
set(app "${work}/app")

function(expect result output)
    execute_process(COMMAND "${BID}" ${ARGN} RESULT_VARIABLE status OUTPUT_VARIABLE out
        ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${status}" STREQUAL "${result}" OR NOT "${out}" STREQUAL "${output}")
        message(FATAL_ERROR "bid ${ARGN}: expected ${result} '${output}', got ${status} '${out}' ${err}")
    endif()
    set(err "${err}" PARENT_SCOPE)
endfunction()

function(reject pattern expr)
    file(WRITE "${source}" "${expr}\n")
    expect(1 "" check ${ARGN} "${source}")
    if(NOT err MATCHES "error: .*${pattern}")
        message(FATAL_ERROR "expected '${pattern}' for ${expr}, got ${err}")
    endif()
endfunction()

expect(0 "42\n" eval "0x10 + 0B1010 + 0o20")
expect(0 "127\n" eval "0X7f + 0b0 + 0O0")
expect(0 "101.25\n" eval "1e+2 + 12.5E-1")
expect(0 "128578\n" eval "'🙂'")
expect(0 "20013\n" eval "'中'")
expect(0 "39\n" eval [=['\'']=])
expect(0 "0\n" eval [=['\0']=])
expect(0 "10\n" eval [=['\n']=])
expect(0 "-2147483648\n" eval "-0x80000000")
expect(0 "-9223372036854775808\n" eval --num64 "-0009223372036854775808")
expect(0 "5.5\n" eval --num64 "3 + 5 * 5e-1")
expect(0 "true\n" eval --num64 "9007199254740993 > 9007199254740992")
expect(0 "42\n" eval --num64 "num(double(42))")
expect(1 "" eval --num64 "num(1e30)")
if(NOT err MATCHES "numeric conversion out of range")
    message(FATAL_ERROR "missing conversion check: ${err}")
endif()

file(WRITE "${source}" [=[
define("MIN", -0x8000000000000000);
define("MAX", 9223372036854775807);
define("LIMIT", 0x20000000000001);
define("PRECISE", LIMIT > LIMIT - 1 && LIMIT != LIMIT - 1 && LIMIT - 1 <= LIMIT);
define("WRAP", MAX + 1);
define("POWER", MAX * MAX);
define("MIX", 3 + 0.5 * 5);
define("MIXED_OK", MIX > 5 && 6 > MIX);
var main() => {
    switch (-LIMIT) {
        case -1: return 10;
        case -0x20000000000001: break;
        default: return 11;
    }
    switch (MIN) {
        case -MIN: break;
        default: return 12;
    }
    print("{num} {num} {num}\n", WRAP, MIN - 1, -MIN);
    print("{bool} {num} {num} {bool}\n", PRECISE, POWER, MIX, MIXED_OK);
}
]=])
set(wide "-9223372036854775808 9223372036854775807 -9223372036854775808\ntrue 1 5.5 true\n")
expect(0 "${wide}" run --num64 "${source}")
expect(0 "${wide}" run -O3 --num64 "${source}")
expect(0 "" build --num64 -O2 "${source}" -o "${app}")
execute_process(COMMAND "${app}" RESULT_VARIABLE status OUTPUT_VARIABLE out TIMEOUT 5)
if(NOT "${status}" STREQUAL "0" OR NOT "${out}" STREQUAL "${wide}")
    message(FATAL_ERROR "wide AOT returned ${status} '${out}'")
endif()

# One path compiled at both widths must never reuse the other width's constants.
file(WRITE "${source}" [=[
define("NEXT", 2147483647 + 1);
var main() => print("{num} {num}", NEXT, 0x7fffffff + 1);
]=])
expect(0 "-2147483648 -2147483648" run --num32 "${source}")
expect(0 "2147483648 2147483648" run "${source}")
expect(0 "2147483648 2147483648" run --num64 "${source}")
expect(0 "-2147483648 -2147483648" run --num32 "${source}")

reject("integer exceeds i32" "0x80000000" --num32)
reject("integer exceeds i32" "-0x80000001" --num32)
reject("integer exceeds i64" "9223372036854775808" --num64)
reject("integer exceeds i64" "-9223372036854775809" --num64)
reject("integer exceeds i64" "0xfffffffffffffffff" --num64)
reject("invalid base-2" "0b102")
reject("invalid base-8" "0o8")
reject("invalid base-16" "0x")
reject("invalid base-16" "0x0x12")
reject("expected exponent digits" "1e-")
reject("floating-point literal out of range" "1e9999")
reject("character literal" "''")
reject("character literal" "'ab'")
reject("character literal" "'未")
reject("unknown character escape" [=['\q']=])
reject("cannot combine" "1 + 1.0" --num32)
expect(0 "2\n" eval "1 + 1.0")
expect(0 "2147483648\n" eval "2147483647 + 1")
expect(0 "2500000000\n" eval "50000 * 50000")
expect(0 "2\n" eval "true ? 2 : 3.5")
expect(0 "2.5\n" eval "[1, 2.5, 3][1]")
reject("integer division overflow" [=[define("N", -9223372036854775808 / -1); var main() => {}]=] --num64)
reject("division by zero in define" [=[define("N", 1 / 0.0); var main() => {}]=] --num64)
reject("duplicate case" "var main() => { switch(65) { case 'A': break; case 0x41: break; } }")
foreach(op IN ITEMS "/" "%")
    expect(1 "" eval --num64 -O2 "-9223372036854775808 ${op} -1")
    if(NOT err MATCHES "integer division overflow")
        message(FATAL_ERROR "missing integer overflow check for ${op}: ${err}")
    endif()
endforeach()
expect(0 "2147483648\n" eval "2147483648")
expect(0 "-2147483649\n" eval "-0x80000001")
expect(0 "-9223372036854775808\n" eval "-9223372036854775808")
expect(0 "9223372036854775807\n" eval "0x7fffffffffffffff")
expect(0 "2147483647\n" eval --num32 "-2147483648 - 1")
expect(0 "-2147483649\n" eval "-2147483648 - 1")
expect(2 "" eval --num32 --num64 "1")
reject("integer exceeds i64" "0x8000000000000000")
file(WRITE "${work}/big.bid" "var large() => 4294967296;")
file(WRITE "${source}" [=[var big=import("big");
var main()=>{var n=2147483647; print("{num} {num}", big.large(), n + 1);}]=])
expect(0 "4294967296 2147483648" run "${source}")
expect(0 "4294967296 2147483648" run --cache-info "${source}")
if(NOT err MATCHES "cache hit")
    message(FATAL_ERROR "automatic width cache miss: ${err}")
endif()
expect(1 "" check --num32 "${source}")
expect(0 "" build -O2 "${source}" -o "${app}")
execute_process(COMMAND "${app}" RESULT_VARIABLE status OUTPUT_VARIABLE out TIMEOUT 5)
if(NOT status EQUAL 0 OR NOT out STREQUAL "4294967296 2147483648")
    message(FATAL_ERROR "incorrect inferred ABI: ${status} ${out}")
endif()
file(WRITE "${work}/big.bid" "var large() => 42;")
expect(0 "42 -2147483648" run "${source}")
file(WRITE "${source}" [=[define("BASE", 50000);
var main()=>{var const x=BASE; print("{num} {num}", x, x*x);}]=])
expect(0 "50000 2500000000" run "${source}")
expect(0 "50000 2500000000" run --cache-info "${source}")
if(NOT err MATCHES "cache hit")
    message(FATAL_ERROR "inferred ABI was not reused: ${err}")
endif()
expect(0 "50000 -1794967296" run --num32 "${source}")
expect(0 "3000000000\n" eval "num(3000000000.5)")
expect(0 "-3000000000\n" eval "num(-3000000000.5)")
expect(1 "" eval --num32 "num(3000000000.5)")
file(REMOVE_RECURSE "${work}")
