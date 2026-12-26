string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/recursion-${suffix}")
file(MAKE_DIRECTORY "${work}")
set(ENV{BID_CACHE_DIR} "${work}/cache")
set(source "${work}/main.bid")
set(app "${work}/app")

function(expect code stdout pattern)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE status OUTPUT_VARIABLE out
        ERROR_VARIABLE err TIMEOUT 15)
    if(NOT "${status}" STREQUAL "${code}" OR NOT "${out}" STREQUAL "${stdout}"
        OR NOT err MATCHES "${pattern}")
        message(FATAL_ERROR "${ARGN} returned ${status}: ${out}${err}")
    endif()
endfunction()

function(reject pattern program)
    file(WRITE "${source}" "${program}\n")
    expect(1 "" "error: .*${pattern}" "${BID}" check --no-cache "${source}")
endfunction()

set(demo "${CMAKE_CURRENT_LIST_DIR}/recursion.bid")
expect(0 "" "" "${BID}" check "${demo}")
expect(0 "ok\n" "syntax hit" "${BID}" run -O0 --cache-info "${demo}")
expect(0 "ok\n" "" "${BID}" run -O3 --num64 --no-cache "${demo}")
expect(0 "" "" "${BID}" build --num32 -O2 "${demo}" -o "${app}")
expect(0 "ok\n" "^$" "${app}")

# The caller can have no base of its own. One concrete base in the cycle is enough here.
file(WRITE "${source}" [=[
var one() => 1;
var a(n) => n == 0 ? one() : b(n - 1);
var b(n) => a(n);
@tailrec var mixed(n) => n == 0 ? 0 : (n == 1 ? 1.5 : mixed(n - 1));
var main() => print("{num} {double}", b(8), mixed(10));
]=])
expect(0 "1 1.5" "" "${BID}" run --no-cache "${source}")

# Check the loop before LLVM optimization, including argument swaps and multiple exits.
file(WRITE "${source}" [=[
@tailrec var flip(n,x,y) => n == 0 ? x : (n % 2 == 0 ? flip(n-1,y,x) : flip(n-1,x,y));
var main() => print(flip(1000002, 0, 42));
]=])
expect(0 "42" "" "${BID}" run -O0 "${source}")
execute_process(COMMAND "${BID}" ir --no-cache -O0 "${source}" RESULT_VARIABLE code
    OUTPUT_VARIABLE ir ERROR_VARIABLE err TIMEOUT 10)
string(REGEX MATCHALL "call [^\n]*@bid[.]flip[(]" calls "${ir}")
list(LENGTH calls number)
if(NOT code EQUAL 0 OR NOT number EQUAL 1 OR NOT ir MATCHES "tail.loop" OR ir MATCHES "llvm.frameaddress")
    message(FATAL_ERROR "expected one external call and a loop: ${err}\n${ir}")
endif()

# Guarded returns keep source import order after syntax-cache reconstruction.
file(WRITE "${work}/value.bid" "var marker = print_value(); var print_value() => { print(1); return 42; }")
file(WRITE "${work}/flag.bid" "var ok = init(); var init() => { print(2); return true; }")
file(WRITE "${source}" [=[
var choose() => {
    return import("value").marker if import("flag").ok;
    return 0;
}
var main()=>print(choose());
]=])
expect(0 "" "" "${BID}" check "${source}")
expect(0 "1242" "syntax hit" "${BID}" run --cache-info "${source}")
expect(0 "1242" "" "${BID}" run --no-cache "${source}")

# Large by-value arguments can consume the stack well before the call count limit.
string(REPEAT "1," 255 values)
file(WRITE "${source}" "var sum(n,a)=>n<=0 ? 0 : a[n%256]+sum(n-1,a); var main()=>print(sum(5000,[${values}1]));")
expect(1 "" "recursion depth limit" "${BID}" run --no-cache --num64 -O0 "${source}")
file(WRITE "${source}" "var dive(n)=>n==0 ? 1 : dive(n-1)+1; var main()=>print(dive(50000));")
expect(1 "" "recursion depth limit" "${BID}" run --no-cache -O3 "${source}")
expect(0 "" "" "${BID}" build --no-cache -O0 "${source}" -o "${app}")
expect(1 "" "recursion depth limit" "${app}")

# The later interface implementation closes a cycle after the first dispatch.
file(WRITE "${source}" [=[
@interface var Step() => { var count(n); }
var End() => { var count(n) => 0; }
var Next() => {
    var count(n) => n == 0 ? 0 : 1 + down(Step(this), n - 1);
}
var down(step,n) => step.count(n);
var main() => {
    var start = down(Step(End()), 1);
    print(down(Step(Next()), 5000));
}
]=])
expect(1 "" "recursion depth limit" "${BID}" run --no-cache "${source}")

reject("cannot infer recursive return type" "var f(n)=>f(n); var main()=>f(1);")
reject("cannot infer recursive return type" "var a(n)=>b(n); var b(n)=>a(n); var main()=>a(1);")
reject("conditional branches" "var f(n)=>n==0?1:(n==1?true:f(n-1)); var main()=>f(2);")
reject("@tailrec requires a direct recursive return" "@tailrec var f(n)=>n+1; var main()=>{}")
reject("@tailrec requires a direct self call" "@tailrec var f(n)=>n==0?1:n*f(n-1); var main()=>{}")
reject("@tailrec requires a direct self call" "@tailrec var f(n)=>n==0?1:f(f(n-1)); var main()=>f(2);")
reject("@tailrec cannot change parameter types" "@tailrec var f(n)=>n==0?1:f(1.0); var main()=>f(2);")
reject("cannot assign to const" "const n=1; var main()=>{n++;}")
reject("cannot assign to const" "var main()=>{for(const x in [1,2]) x++;}")
reject("if requires a bool" "var main()=>{return 1 if 1;}")
reject("outside loop" "var main()=>{break if false;}")
reject("not all paths return" "var f(x)=>{return 1 if x;} var main()=>f(true);")

# Parser and function inference limits must also compose safely.
string(REPEAT "+1" 450 chain)
string(REPEAT "if(true)" 450 branches)
foreach(kind IN ITEMS expression statement)
    set(text "var main()=>f0();")
    foreach(i RANGE 0 8)
        math(EXPR j "${i}+1")
        if(kind STREQUAL "expression")
            string(APPEND text "\nvar f${i}()=>f${j}()${chain};")
        else()
            string(APPEND text "\nvar f${i}()=>{${branches}return f${j}();return 0;}")
        endif()
    endforeach()
    reject("semantic analysis too deeply nested" "${text}\nvar f9()=>0;")
endforeach()
file(REMOVE_RECURSE "${work}")
