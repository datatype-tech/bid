set(source "${CMAKE_CURRENT_BINARY_DIR}/advanced.bid")
function(run_case program status output diagnostic)
    file(WRITE "${source}" "${program}\n")
    execute_process(COMMAND "${BID}" run --no-cache -O2 ${ARGN} "${source}"
        RESULT_VARIABLE actual OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${actual}" STREQUAL "${status}" OR NOT out STREQUAL output OR NOT err MATCHES "${diagnostic}")
        message(FATAL_ERROR "${program} returned ${actual}, stdout=${out}, stderr=${err}")
    endif()
endfunction()

set(report_chain [=[var test=import("std.test");
    var depth=0;
    var nested()=>{
        depth++;
        if (depth == LIMIT) return true;
        test.register("next", nested);
        return test.run() == 0;
    }
    var main()=>{
        test.register("first", nested);
        if (test.report() != 0) return 1;
        return test.report();
    }]=])
string(REPLACE "LIMIT" "64" at_limit "${report_chain}")
string(REPLACE "LIMIT" "65" too_deep "${report_chain}")
set(reports "")
foreach(i RANGE 1 64)
    string(APPEND reports "${i} passed, 0 failed\n")
endforeach()

foreach(mode IN ITEMS "" --num64)
    run_case("var main()=>{var x=256; print(byte(x));}" 1 "" "byte out of range" ${mode})
    run_case("var main()=>{var i=2; return [1,2][i];}" 1 "" "array index out of bounds" ${mode})
    run_case("var main()=>{var zero=0; return 1/zero;}" 1 "" "division by zero" ${mode})
    run_case("var main()=>print(byte(-1));" 1 "" "byte out of range" ${mode})
    run_case("var main()=>print(byte(256));" 1 "" "byte out of range" ${mode})
    run_case("var main()=>print(char(0xd800));" 1 "" "invalid Unicode scalar" ${mode})
    run_case("var main()=>print(char(0x110000));" 1 "" "invalid Unicode scalar" ${mode})
    run_case([=[var test=import("std.test");
        var main()=>{
            test.assert(true, "pass");
            test.register("later", ()=>false);
            return test.run();
        }]=] 1 "1 passed, 1 failed\n" "FAIL later" ${mode})
    run_case("${at_limit}" 0 "${reports}64 passed, 0 failed\n" "^$" ${mode})
    run_case("${too_deep}" 1 "" "test report nesting limit exceeded" ${mode})
endforeach()
run_case([=[var std=import("std");
    var main()=>{
        var xs=std.collections.numbers();
        xs.push(5000000000);
        var bad=std.result(xs.get(4294967296));
        if (bad.ok || bad.error == "") return 1;
        for (var x in xs) print(x);
        return 0;
    }]=] 0 "5000000000" "^$" --num64)
foreach(mode IN ITEMS "" --num64)
    run_case([=[var std=import("std");
        var main()=>{
            var n=std.atomic.create(10);
            var work=std.thread.spawn(()=>n.add(5));
            if (work.join()!=10 || !work.ready() || work.join()!=10) return 1;
            if (n.exchange(3)!=15 || n.load()!=3) return 2;
            n.store(42);
            return n.load();
        }]=] 42 "" "^$" ${mode})
endforeach()
