# Keep optional SDKs and emulators out of the host-only test path.
find_program(READOBJ NAMES llvm-readobj-18 llvm-readobj)
find_program(NM NAMES llvm-nm-18 llvm-nm)
find_program(OBJDUMP NAMES llvm-objdump-18 llvm-objdump)
find_program(WASM_LD NAMES wasm-ld-18 wasm-ld)
find_program(MAC_LD NAMES ld64.lld-18 ld64.lld)
find_program(NODE NAMES node)
find_program(ARM_CC NAMES aarch64-linux-gnu-gcc)
find_program(QEMU NAMES qemu-aarch64)
if((CASE STREQUAL "macos" AND (NOT MAC_LD OR NOT READOBJ OR NOT OBJDUMP)) OR
   (CASE STREQUAL "wasm" AND NOT WASM_LD) OR
   (CASE STREQUAL "linux_arm64" AND (NOT ARM_CC OR NOT QEMU OR
        NOT EXISTS "/usr/aarch64-linux-gnu/lib/ld-linux-aarch64.so.1")))
    message(STATUS "Target tools unavailable for ${CASE}")
    return()
endif()

string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/${CASE} test ${suffix}")
file(MAKE_DIRECTORY "${work}")
set(root "${CMAKE_CURRENT_LIST_DIR}/..")
file(COPY "${root}/examples/shared/main.bid" "${root}/examples/shared/math.bid" DESTINATION "${work}")
file(APPEND "${work}/math.bid" [=[
private var const factor = 2;
private var helper(x) => x * factor;
export var twice(x) => helper(x);
export var divide(x, y) => x / y;
export var answer() => 42;
export var price() => 2.5;
export var noop() => {}
export var at(i) => {
    var data = [17, 42];
    return data[i];
}
]=])
file(WRITE "${work}/runtime.bid" [=[
var c = import("std.collections");
export var total(x) => {
    var list = c.numbers();
    list.push(x);
    list.push(1);
    return list.get(0) + list.get(1);
}
]=])

function(run expected pattern)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" RESULT_VARIABLE status
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
    if(NOT "${status}" STREQUAL "${expected}" OR NOT "${out}${err}" MATCHES "${pattern}")
        message(FATAL_ERROR "${ARGN} exited ${status}, expected ${expected} and /${pattern}/\n${out}${err}")
    endif()
    set(out "${out}" PARENT_SCOPE)
endfunction()

if(CASE STREQUAL "shared")
    run(0 "cache disabled" "${BID}" build --target linux --shared --num32 --cache-info math.bid)
    run(0 "42 120" "${BID}" run main.bid --link math.so)
    run(0 "" "${BID}" build --shared --num64 -O3 math.bid -o wide.so)
    file(WRITE "${work}/wide.bid" [=[
var n = import("std.native");
var main() => print(n.call("factorial", "i64(i64)", 20));
]=])
    run(0 "2432902008176640000" "${BID}" run wide.bid --link wide.so)
    run(0 "" "${BID}" build --shared --num32 -O2 runtime.bid)
    file(WRITE "${work}/load.bid" [=[
var ffi = import("std.ffi");
var main() => {
    var lib = ffi.open("./runtime.so");
    if (!lib.has("total") || lib.has("bid_alloc")) return 1;
    for (var i in 0..2000) if (lib.call_i32("total", i) != i+1) return 2;
    return lib.close() ? 0 : 3;
}
]=])
    run(0 "" "${BID}" run load.bid)
    # The public wrapper must allow a native callback to enter a second
    # exported function without destroying the first invocation's arena.
    file(APPEND "${work}/runtime.bid" [=[
var n = import("std.native");
export var outer(x) => {
    var list = c.numbers();
    list.push(x);
    var y = n.call("callback", "i32(i32)", x);
    return list.get(0) + y;
}
]=])
    file(WRITE "${work}/callback.c" "extern int total(int);\nint callback(int x) { return total(x); }\n")
    run(0 "" "${BID}" build --shared --num32 runtime.bid --link callback.c)
    file(WRITE "${work}/outer.bid" [=[
var n = import("std.native");
var main() => print(n.call("outer", "i32(i32)", 21));
]=])
    run(0 "43" "${BID}" run outer.bid --link runtime.so)
    if(NM)
        run(0 "factorial" "${NM}" -D --defined-only math.so)
        if(out MATCHES "helper|bid[.]")
            message(FATAL_ERROR "unexpected public symbol: ${out}")
        endif()
    endif()
    file(SHA256 "${work}/math.so" before)
    run(1 "linking failed" "${BID}" build --shared runtime.bid -o math.so)
    file(SHA256 "${work}/math.so" after)
    if(NOT before STREQUAL after)
        message(FATAL_ERROR "failed shared link replaced previous output")
    endif()
    run(1 "refusing to overwrite" "${BID}" build --shared math.bid --link math.so -o math.so)
    run(1 "cannot declare main" "${BID}" build --shared main.bid)
    file(WRITE "${work}/bad.bid" "var hidden(x) => x;")
    run(1 "requires an 'export var'" "${BID}" build --shared bad.bid)
    file(WRITE "${work}/bad.bid" "export var printf(x) => x;")
    run(1 "reserved export" "${BID}" build --shared bad.bid)
    file(WRITE "${work}/bad.bid" "export var name() => \"unsafe pointer\";")
    run(1 "must return" "${BID}" build --shared bad.bid)
    file(WRITE "${work}/bad.bid" "var state = 42; export var read_state() => state;")
    run(1 "constant globals" "${BID}" build --shared bad.bid)
    file(WRITE "${work}/bad.bid" [=[
var n = import("std.native");
export var add(a,b) => n.call("add","i32(i32,i32)",a,b);
]=])
    run(1 "conflicts with a native import" "${BID}" build --shared bad.bid)
elseif(CASE STREQUAL "targets")
    run(2 "unknown target" "${BID}" build --target=no-such-platform)
    run(2 "specified twice" "${BID}" build --target linux --target wasm)
    run(2 "requires build" "${BID}" run --target mac)
    run(2 "requires non-incremental" "${BID}" run --shared)
    run(2 "requires non-incremental" "${BID}" build --shared --incremental)
    run(2 "Linux target" "${BID}" build --target wasm --cxx)
    foreach(target IN ITEMS linux-x64 linux-arm64 windows-x64 macos-x64 macos-arm64 wasm32-wasi)
        run(0 "target triple" "${BID}" ir --target=${target} --shared math.bid)
        run(0 "" "${BID}" obj --target ${target} --shared math.bid -o "${target}.o")
        run(0 "" "${BID}" bc --target ${target} --shared math.bid -o "${target}.bc")
        if(NOT target MATCHES "^linux-")
            run(1 "POSIX Bid runtime" "${BID}" build --target ${target} --shared runtime.bid)
        endif()
    endforeach()
    run(1 "target or layout mismatch" "${BID}" build --target wasm --link windows-x64.bc main.bid)
    run(0 "wasm32-unknown-wasi" "${BID}" ir --target wasm32 main.bid)
    run(0 "arm64-apple-macosx" "${BID}" ir --target mac main.bid)
elseif(CASE STREQUAL "linux_arm64")
    run(0 "" "${BID}" build --shared --target linux-arm64 --num32 -O2 math.bid)
    run(0 "" "${BID}" build --target linux-arm64 --link math.so main.bid)
    run(0 "42 120" "${QEMU}" -L /usr/aarch64-linux-gnu ./main)
    run(0 "" "${CMAKE_COMMAND}" -S "${root}" -B arm -DBID_RUNTIME_ONLY=ON
        -DCMAKE_SYSTEM_NAME=Linux "-DCMAKE_C_COMPILER=${ARM_CC}")
    run(0 "" "${CMAKE_COMMAND}" --build arm --target bidrt)
    run(0 "" "${BID}" build --target linux-arm64 --link arm/libbidrt.a "${root}/tests/collections.bid" -o app)
    run(0 "a1b2 done" "${QEMU}" -L /usr/aarch64-linux-gnu ./app)
elseif(CASE STREQUAL "macos")
    foreach(arch IN ITEMS arm64 x64)
        if(arch STREQUAL "arm64")
            set(cpu "aarch64")
        else()
            set(cpu "x86_64")
        endif()
        run(0 "" "${BID}" build --shared --target macos-${arch} --num32 -O2 math.bid -o "${arch}.dylib")
        run(0 "Arch: ${cpu}" "${READOBJ}" --file-headers "${arch}.dylib")
        if(NOT out MATCHES "FileType: DynamicLibrary")
            message(FATAL_ERROR "expected Mach-O dynamic library: ${out}")
        endif()
        run(0 "" "${BID}" build --target macos-${arch} --link "${arch}.dylib" main.bid -o "${arch}")
        run(0 "@rpath/${arch}.dylib" "${OBJDUMP}" --macho --dylibs-used "${arch}")
    endforeach()
    run(1 "matching macOS architecture" "${BID}" build --target macos --link x64.dylib main.bid)
    run(1 "unsupported macOS" "${BID}" build --target macos --link math.bid main.bid)
elseif(CASE STREQUAL "wasm")
    run(0 "" "${BID}" build --target wasm --shared --num32 -O2 math.bid)
    run(0 "" "${BID}" build --target wasm32 --shared --num64 math.bid -o wide.wasm)
    run(1 "unsupported Wasm" "${BID}" build --target wasm --link math.wasm main.bid)
    run(0 "" "${BID}" obj --target wasm --shared --num32 math.bid -o math.o)
    run(1 "wasi-libc" "${CMAKE_COMMAND}" -E env "BID_WASI_LIBDIR=${work}" "${BID}" build --target wasm main.bid)
    if((EXISTS "/usr/lib/wasm32-wasi/crt1-command.o" OR DEFINED ENV{BID_WASI_LIBDIR}) AND
       (EXISTS "${LLVM_PREFIX}/lib/clang/18/lib/wasi/libclang_rt.builtins-wasm32.a" OR DEFINED ENV{BID_WASI_BUILTINS}))
        run(0 "" "${BID}" build --target wasm32-wasi --link math.o main.bid)
    endif()
    if(NODE)
        run(0 "Wasm exports OK" "${NODE}" "${CMAKE_CURRENT_LIST_DIR}/wasm.cjs")
        if(EXISTS "${work}/main.wasm" AND NOT out MATCHES "42 120")
            message(FATAL_ERROR "WASI output missing: ${out}")
        endif()
    endif()
endif()
file(GLOB leftovers "${work}/.bid-*")
if(leftovers)
    message(FATAL_ERROR "leftover staging files: ${leftovers}")
endif()
file(REMOVE_RECURSE "${work}")
