string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/native link ${suffix}")
file(MAKE_DIRECTORY "${work}")
set(ENV{BID_CACHE_DIR} "${work}/cache")

function(invoke status expected)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" RESULT_VARIABLE result
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
    if(NOT "${result}" STREQUAL "${status}" OR NOT "${out}${err}" MATCHES "${expected}")
        message(FATAL_ERROR "${ARGN} returned ${result} (expected ${status} ${expected}), stdout=${out}, stderr=${err}")
    endif()
    set(out "${out}" PARENT_SCOPE)
endfunction()

file(WRITE "${work}/fixture.c" [=[
#include <stdint.h>
#include <string.h>
static int32_t value;
void api_save(const char *text) { value = strcmp(text, "你好") ? -1 : 42; }
int32_t api_load(void) { return value; }
double api_scale(double x, int32_t y) { return x * y; }
int64_t api_wide(int64_t x) { return x + INT64_C(5000000000); }
int32_t api_sum(int32_t a, int32_t b) { return a + b; }
]=])
invoke(0 "" cc -std=c17 -O2 -c -fPIC fixture.c -o fixture.o)
invoke(0 "" ar rcs "my lib.a" fixture.o)
invoke(0 "" cc -shared fixture.o -Wl,-soname,libfixture.so.1 -o libfixture.so.1)
file(WRITE "${work}/mathlib.bid" [=[
var n = import("std.native");
var add(x, y) => n.call("api_sum", "i32(i32,i32)", x, y);
]=])
file(WRITE "${work}/main.bid" [=[
var lib = import("mathlib");
var std = import("std");
var main() => {
    std.native.call("api_save", "void(str)", "你好");
    var x = std.native.call("api_load", "i32()");
    var y = std.native.call("api_scale", "f64(f64,i32)", 0.5, -5);
    var z = std.native.call("api_wide", "i64(i64)", -1);
    if (x != 42 || y != -2.5 || z <= 0) return 1;
    print("{num} {num} {str}", lib.add(x, -2), z, std.process.arg(1));
}
]=])
invoke(0 "40 4999999999 hello" "${BID}" run -O2 --link fixture.c main.bid -- hello)
invoke(0 "object cache hit" "${BID}" build -O2 --cache-info --link "my lib.a" -o app)
invoke(0 "40 4999999999 static" "${work}/app" static)
invoke(0 "" "${BID}" build -O2 --link=libfixture.so.1 -o shared)
invoke(0 "40 4999999999 shared" "${work}/shared" shared)
foreach(pass RANGE 1 2)
    invoke(0 "40 4999999999 object" "${BID}" run --link fixture.o main.bid -- object)
    invoke(0 "" "${BID}" build --incremental -O2 --link fixture.o -o incremental)
    invoke(0 "40 4999999999 split" "${work}/incremental" split)
endforeach()
invoke(0 "call i32 @api_sum" "${BID}" ir -O2)
if(out MATCHES "dlsym|bid_ffi_|i32[(]i32,i32[)]")
    message(FATAL_ERROR "native call contains runtime dispatch or descriptors")
endif()
invoke(1 "native i64 result" "${BID}" check --num32)
invoke(1 "refusing to overwrite link input" "${BID}" build --link fixture.c -o fixture.c)
invoke(1 "regular native link input" "${BID}" build --link missing.a -o app)
invoke(1 "linking failed" "${BID}" build -O2 -o app)
invoke(0 "40 4999999999 old" "${work}/app" old)
invoke(1 "linking failed" "${BID}" run -O2)
invoke(2 "require build or run" "${BID}" check --link fixture.o)
invoke(2 "target requires" "${BID}" run --target windows-x64)
invoke(1 "POSIX Bid runtime" "${BID}" build --target windows-x64 -o unsupported.exe)
invoke(2 "missing native link input" "${BID}" build --link)
invoke(2 "non-incremental" "${BID}" build --incremental --link test.bc)

function(reject diagnostic body)
    file(WRITE "${work}/invalid.bid" "var n=import(\"std.native\");var main()=>{${body}}")
    invoke(1 "${diagnostic}" "${BID}" check invalid.bid)
endfunction()
reject("invalid or reserved" [=[n.call("bid_alloc","i32()");]=])
reject("invalid or reserved" [=[n.call("bad name","i32()");]=])
reject("invalid or reserved" [=[n.call("printf","i32(str)","x");]=])
reject("string literals" [=[var name="sum";n.call(name,"i32()");]=])
reject("invalid native signature" [=[n.call("sum","i32(i32,)");]=])
reject("invalid native signature" [=[n.call("sum","str()");]=])
reject("invalid native signature" [=[n.call("sum","i32(void)");]=])
reject("argument 1 expects double" [=[n.call("sum","i32(f64)",1);]=])
reject("expects 2 arguments" [=[n.call("sum","i32(i32,i32)",1);]=])
reject("exceeds i32 range" [=[n.call("sum","i32(i32)",2147483648);]=])
reject("conflicting native" [=[n.call("sum","i32(i32)",1);n.call("sum","void(i32)",1);]=])
file(WRITE "${work}/bounds.bid" [=[var n=import("std.native"); var main()=>{
    var x=2147483648;return n.call("api_sum","i32(i32,i32)",x,0);
}]=])
invoke(1 "exceeds i32 range" "${BID}" run --link fixture.o bounds.bid)
file(WRITE "${work}/sum.bid" [=[var lib=import("mathlib"); var main()=>lib.add(40,2);]=])
# Replacing an archive must change the result even when the Bid object hits.
invoke(42 "" "${BID}" run -O2 --link "my lib.a" sum.bid)
file(WRITE "${work}/fixture.c" "int api_sum(int a,int b){return a-b;}\n")
invoke(0 "" cc -c fixture.c -o fixture.o)
invoke(0 "" ar rcs "my lib.a" fixture.o)
invoke(38 "object cache hit" "${BID}" run --cache-info -O2 --link "my lib.a" sum.bid)
file(GLOB leftovers "${work}/.bid-*")
if(leftovers)
    message(FATAL_ERROR "temporary files left after link: ${leftovers}")
endif()
file(REMOVE_RECURSE "${work}")
