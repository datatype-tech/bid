find_program(DISASSEMBLER NAMES llvm-dis-18 llvm-dis REQUIRED)
find_program(ASSEMBLER NAMES llvm-as-18 llvm-as REQUIRED)
string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/native-bc-${suffix}")
file(MAKE_DIRECTORY "${work}")
set(ENV{BID_CACHE_DIR} "${work}/cache")
function(invoke status expected)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" RESULT_VARIABLE result
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 20)
    if(NOT "${result}" STREQUAL "${status}" OR NOT "${out}${err}" MATCHES "${expected}")
        message(FATAL_ERROR "${ARGN} returned ${result}, stdout=${out}, stderr=${err}")
    endif()
    set(out "${out}" PARENT_SCOPE)
endfunction()

function(assemble text)
    file(WRITE "${work}/input.ll" "${text}\n")
    invoke(0 "" "${ASSEMBLER}" input.ll -o input.bc)
endfunction()

file(WRITE "${work}/main.bid" [=[var n=import("std.native");
var main()=>n.call("step","i32(i32,i32)",40,2);
]=])
assemble([=[define i32 @step(i32 %x, i32 %y) {
    %v = add i32 %x, %y
    ret i32 %v
}]=])
invoke(0 "" "${BID}" build --emit-bc -O3 --link input.bc)
invoke(0 "ret i32 42" "${DISASSEMBLER}" main.bc -o -)
invoke(0 "" "${BID}" bc --target windows-x64 main.bid -o windows.bc)
invoke(0 "windows-gnu" "${DISASSEMBLER}" windows.bc -o -)
invoke(0 "ret i32 42" "${BID}" ir -O3 --link input.bc)
if(out MATCHES "call i32 @step")
    message(FATAL_ERROR "expected inlining across LLVM modules")
endif()
invoke(42 "" "${BID}" run -O2 --link input.bc)
invoke(0 "" "${BID}" obj --link input.bc -o result.o)
invoke(1 "refusing to overwrite link input" "${BID}" obj --link input.bc -o input.bc)
invoke(1 "multiply defined|Linking globals" "${BID}" ir --link input.bc --link input.bc)
# Temporary optnone groups must not erase or conflict with imported LLVM hints.
file(WRITE "${work}/policies.bid" [=[var n=import("std.native");
@optimize("O2") var identity(x)=>x;
var main()=>n.call("step","i32(i32,i32)",identity(40),2);
]=])
foreach(policy IN ITEMS "alwaysinline" "minsize optsize" "noinline optnone")
    assemble("define i32 @step(i32 %x, i32 %y) ${policy} { ret i32 42 }")
    invoke(0 "${policy}" "${BID}" ir -O0 policies.bid --link input.bc)
    invoke(42 "" "${BID}" run -O3 policies.bid --link input.bc)
endforeach()
assemble("define i32 @step(i32 %x, i32 %y) \"bid.paused\"=\"1111\" { ret i32 42 }")
invoke(1 "reserved attribute" "${BID}" ir policies.bid --link input.bc)
assemble("define i32 @step(i32 %x, i32 %y) { ret i32 43 }")
invoke(43 "" "${BID}" run -O2 --link input.bc)
assemble("define double @step(i32 %x, i32 %y) { ret double 3.0 }")
invoke(1 "incompatible or reserved" "${BID}" ir --link input.bc)
assemble("define i32 @main() { ret i32 1 }")
invoke(1 "incompatible or reserved" "${BID}" ir --link input.bc)
assemble("target triple = \"aarch64-unknown-linux-gnu\"\ndefine i32 @step(i32 %x, i32 %y) { ret i32 2 }")
invoke(1 "target or layout mismatch" "${BID}" ir --link input.bc)
file(WRITE "${work}/input.bc" "invalid data")
invoke(1 "invalid LLVM bitcode" "${BID}" ir --link input.bc)
file(REMOVE_RECURSE "${work}")
