# Generate a real Windows x64 object, a static COFF archive, a DLL and its
# import library on the Linux build host. No target SDK is needed.
find_program(LLC NAMES llc-18 llc)
find_program(LIBRARIAN NAMES llvm-lib-18 llvm-lib)
find_program(DLLTOOL NAMES llvm-dlltool-18 llvm-dlltool)
find_program(READOBJ NAMES llvm-readobj-18 llvm-readobj)
find_program(LD NAMES ld)
if(LD)
    execute_process(COMMAND "${LD}" -V OUTPUT_VARIABLE emulations ERROR_QUIET)
endif()
if(NOT LLC OR NOT LIBRARIAN OR NOT DLLTOOL OR NOT READOBJ OR NOT emulations MATCHES "i386pep")
    message(STATUS "Windows fixtures unavailable (LLVM tools and GNU ld i386pep required)")
    return()
endif()

string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/Windows link ${suffix}")
file(MAKE_DIRECTORY "${work}")
function(run_ok)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" RESULT_VARIABLE status
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 25)
    if(NOT "${status}" STREQUAL "0")
        message(FATAL_ERROR "${ARGN} returned ${status}\n${out}\n${err}")
    endif()
    set(out "${out}" PARENT_SCOPE)
endfunction()

file(WRITE "${work}/add.ll" [=[
target triple = "x86_64-pc-windows-msvc"
define i32 @add(i32 %a, i32 %b) {
    %sum = add i32 %a, %b
    ret i32 %sum
}
]=])
file(WRITE "${work}/add.def" "LIBRARY add.dll\nEXPORTS\nadd\n")
file(WRITE "${work}/main.bid" [=[
var n = import("std.native");
var main() => {
    var x = n.call("add", "i32(i32,i32)", 19, 23);
    print(x);
    return 1764 / x;
}
]=])

run_ok("${LLC}" -filetype=obj add.ll -o add.obj)
run_ok("${LIBRARIAN}" "/out:static add.LIB" add.obj)
configure_file("${work}/static add.LIB" "${work}/@static.a" COPYONLY)
run_ok("${LD}" -mi386pep --dll -e 0 --export-all-symbols add.obj -o add.dll)
run_ok("${DLLTOOL}" -m i386:x86-64 -d add.def -l import.lib)
run_ok("${BID}" ir --target windows-x64 main.bid)
if(NOT out MATCHES "target triple = \"x86_64-.*windows" OR NOT out MATCHES "call i32 @add\\(")
    message(FATAL_ERROR "expected direct Windows call:\n${out}")
endif()
run_ok("${BID}" obj --target windows-x64 main.bid -o main.obj)
run_ok("${READOBJ}" --file-headers main.obj)
if(NOT out MATCHES "Format: COFF-x86-64")
    message(FATAL_ERROR "expected a COFF object:\n${out}")
endif()

file(WRITE "${work}/math.bid" "var helper(a,b)=>a+b; export var add(a,b)=>helper(a,b);")
run_ok("${BID}" build --target windows --shared --num32 math.bid)
run_ok("${READOBJ}" --coff-exports math.dll)
if(NOT out MATCHES "Name: add" OR out MATCHES "Name: (helper|bid_)")
    message(FATAL_ERROR "unexpected DLL exports: ${out}")
endif()
run_ok("${BID}" build --target windows-x64 main.bid --link math.dll -o client.exe)
run_ok("${READOBJ}" --coff-imports client.exe)
if(NOT out MATCHES "Name: math[.]dll" OR NOT out MATCHES "Symbol: add ")
    message(FATAL_ERROR "wrong DLL name or import: ${out}")
endif()

foreach(input IN ITEMS "static add.LIB" "@static.a" "add.obj" "import.lib" "add.dll")
    run_ok("${BID}" build --target windows-x64 --link "${input}" -O2 main.bid -o "app test.exe")
    run_ok("${READOBJ}" --file-headers --coff-imports "app test.exe")
    if(NOT out MATCHES "Format: COFF-x86-64" OR NOT out MATCHES "Magic: 0x20B" OR
       NOT out MATCHES "AddressOfEntryPoint: 0x[1-9A-Fa-f]")
        message(FATAL_ERROR "invalid PE32+ executable for ${input}:\n${out}")
    endif()
    if(input STREQUAL "add.dll" OR input STREQUAL "import.lib")
        if(NOT out MATCHES "Name: add[.]dll" OR NOT out MATCHES "Symbol: add ")
            message(FATAL_ERROR "no import from ${input}:\n${out}")
        endif()
    elseif(out MATCHES "Name: add[.]dll")
        message(FATAL_ERROR "unexpected DLL dependency for ${input}")
    endif()
endforeach()

file(SHA256 "${work}/app test.exe" before)
file(WRITE "${work}/bad.dll" "not a PE image")
set(bad_inputs "bad.dll")
find_program(MINGW NAMES x86_64-w64-mingw32-g++ x86_64-w64-mingw32-gcc)
if(NOT MINGW)
    # A linked object with a static initializer must not succeed silently
    # when only the minimal entry point is available.
    file(READ "${work}/add.ll" init_ir)
    file(WRITE "${work}/init.ll" "${init_ir}" [=[
define void @setup() { ret void }
@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }]
    [{ i32, ptr, ptr } { i32 65535, ptr @setup, ptr null }]
]=])
    run_ok("${LLC}" -filetype=obj init.ll -o init.obj)
    list(APPEND bad_inputs "init.obj")
endif()
foreach(link IN ITEMS ${bad_inputs} "")
    set(extra_args)
    if(link)
        set(extra_args --link "${link}")
    endif()
    execute_process(COMMAND "${BID}" build --target windows-x64 ${extra_args} main.bid -o "app test.exe"
        WORKING_DIRECTORY "${work}" RESULT_VARIABLE status ERROR_VARIABLE err TIMEOUT 25)
    file(SHA256 "${work}/app test.exe" after)
    if(NOT "${status}" STREQUAL "1" OR NOT err OR NOT before STREQUAL after)
        message(FATAL_ERROR "bad or missing library: status=${status}, stderr=${err}")
    endif()
    if(link STREQUAL "init.obj" AND NOT err MATCHES "MinGW-w64")
        message(FATAL_ERROR "static initializer was not diagnosed: ${err}")
    endif()
endforeach()
file(GLOB leftovers "${work}/.bid-*")
if(leftovers)
    message(FATAL_ERROR "temporary files left after Windows link: ${leftovers}")
endif()
file(REMOVE_RECURSE "${work}")
