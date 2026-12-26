string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
if(NOT WORK)
    set(WORK "${CMAKE_CURRENT_BINARY_DIR}")
endif()
set(work "${WORK}/ranges-${suffix}")
file(MAKE_DIRECTORY "${work}")
set(ENV{BID_CACHE_DIR} "${work}/cache")
set(source "${work}/main.bid")
set(app "${work}/app")

function(expect code output)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE status OUTPUT_VARIABLE out
        ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${status}" STREQUAL "${code}" OR NOT "${out}" STREQUAL "${output}")
        message(FATAL_ERROR "${ARGN}: expected ${code} '${output}', got ${status} '${out}' ${err}")
    endif()
    set(err "${err}" PARENT_SCOPE)
endfunction()

# Numeric and snapshot ranges declare fresh locals. Mutating the loop variable
# cannot affect the cursor, and the bounds use the surrounding scope.
file(WRITE "${source}" [=[
var std = import("std");
var order = 0;
var mark(n) => {
    order = order * 10 + n;
    return n;
}
var fibonacci(n) => {
    var a = 0;
    var b = 1;
    for (i in 0..n) {
        var next = a + b;
        a = b;
        b = next;
    }
    return a;
}
var main() => {
    var total = 0;
    for (var const i in mark(2)..=mark(4)) total += i;
    if (order != 24 || total != 9) return 1;
    for (i in mark(3)..mark(3)) return 2;
    if (order != 2433) return 3;
    for (i in 3..=2) return 4;
    for (i in 2..-1) return 5;
    var i = 2;
    total = 0;
    for (i in i..=i + 2) {
        total += i;
        i = 10;
    }
    if (total != 9 || i != 2) return 6;
    for (i = 1; i < 3; i++) total += i;
    if (total != 12 || i != 3) return 7;
    var last = 3;
    total = 0;
    for (var i in -3 .. last) {
        last = -3;
        if (i == -2) continue;
        if (i == 2) break;
        total += i;
    }
    if (total != -3) return 8;
    total = 0;
    for (x in 0..3) {
        switch (x) {
            case 1: continue;
            default: break;
        }
        for (y in x..=x + 1) total += y;
    }
    if (total != 6) return 9;
    var xs = std.collections.numbers();
    for (n in [1, 2, 3]) xs.push(n);
    for (value in xs) xs.push(value);
    if (xs.length() != 6) return 10;
    var limit = 1;
    for (x in (true ? 2 : 5)..=4 / limit) {
        var bump = [&x]() => x++;
        if (bump() > 4) return 11;
    }
    print(fibonacci(10));
}
]=])
expect(0 "" "${BID}" check "${source}")
expect(0 "55" "${BID}" run --cache-info "${source}")
if(NOT err MATCHES "syntax hit")
    message(FATAL_ERROR "range syntax was not reused: ${err}")
endif()
expect(0 "55" "${BID}" run -O3 --num64 --no-cache "${source}")
expect(0 "" "${BID}" build -O2 --num32 --no-cache "${source}" -o "${app}")
expect(0 "55" "${app}")

# A subtraction-based trip count can overflow for MIN..MAX. A closed upper
# bound must terminate even at MAX and when reached through continue.
foreach(max IN ITEMS 2147483647 9223372036854775807)
    file(WRITE "${source}" "define(\"MAX\", ${max});\n" [=[
define("MIN", -MAX - 1);
var main() => {
    var visits = 0;
    for (i in MIN..MAX) {
        if (i != MIN) return 1;
        visits++;
        break;
    }
    for (i in MAX..MIN) return 2;
    for (i in MIN..MIN) return 3;
    for (i in MIN..=MIN) visits++;
    for (i in MAX - 1..MAX) visits++;
    for (i in MAX - 1..=MAX) {
        if (i < MAX - 1) return 4;
        visits++;
        continue;
    }
    print(visits);
}
]=])
    expect(0 "5" "${BID}" run "${source}")
    expect(0 "5" "${BID}" run -O3 "${source}")
    if(max STREQUAL "2147483647")
        expect(0 "5" "${BID}" run --num32 "${source}")
    else()
        expect(0 "5" "${BID}" run --num64 "${source}")
    endif()
endforeach()

function(reject pattern program)
    file(WRITE "${source}" "${program}\n")
    expect(1 "" "${BID}" check "${source}")
    if(NOT err MATCHES "error: .*${pattern}")
        message(FATAL_ERROR "expected '${pattern}' for ${program}, got ${err}")
    endif()
endfunction()
reject("range start must be num" "var main()=>{for (i in 1.5..2) print(i);}")
reject("range end must be num" "var main()=>{for (var i in 0..=false) print(i);}")
reject("expected expression" "var main()=>{for (i in 0..) print(i);}")
reject("expected expression" "var main()=>{for (i in ..2) print(i);}")
reject("expected '\\)'" "var main()=>{for (i in 1..2..3) print(i);}")
reject("cannot assign to const" "var main()=>{for (var const i in 0..2) i++;}")
reject("range loop requires" "var main()=>{for (i in 2) print(i);}")
reject("worker cannot access global" [=[
var std = import("std");
var top = 3;
var count() => {
    var n = 0;
    for (x in 0..top) n++;
    return n;
}
var main() => {
    var task = std.thread.spawn(count);
    print(task.join());
}
]=])
file(REMOVE_RECURSE "${work}")
