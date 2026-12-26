string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/bind ${suffix}")
file(MAKE_DIRECTORY "${work}")
set(ENV{BID_CACHE_DIR} "${work}/cache")

function(invoke status expected)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" RESULT_VARIABLE result
        OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
    if(NOT "${result}" STREQUAL "${status}" OR NOT "${out}${err}" MATCHES "${expected}")
        message(FATAL_ERROR "${ARGN} returned ${result}, stdout=${out}, stderr=${err}")
    endif()
endfunction()

file(COPY "${CMAKE_CURRENT_LIST_DIR}/../examples/bind/" DESTINATION "${work}")
# A real C++17 archive with two overloads. The declaration list never names mangled symbols.
invoke(0 "" c++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -O2 -c calculator.cpp)
invoke(0 "" ar rcs libcalc.a calculator.o)
foreach(pass RANGE 1 2)
    invoke(0 "" "${BIND}" calculator.bind -o calc.bid --header calculator.hpp --cpp "calc shim.cpp")
endforeach()
invoke(0 "" "${BID}" build -O2 --link "calc shim.cpp" --link libcalc.a --cxx main.bid -o calc)
invoke(0 "^42 2[.]5\n$" "${work}/calc")
file(WRITE "${work}/overflow.bid" [=[var calc=import("calc");
var main()=>calc.add(2147483647,1);
]=])
invoke(0 "" "${BID}" build -O3 --link "calc shim.cpp" --link libcalc.a --cxx overflow.bid -o overflow)
invoke(1 "C[+][+] exception in calculator::add" "${work}/overflow")
# The old C++ adapter cannot silently satisfy a different ABI of the same export.
file(WRITE "${work}/changed.bind" "add calculator::add f64(f64,f64)\n")
invoke(0 "" "${BIND}" changed.bind -o calc.bid --header calculator.hpp --cpp changed.cpp)
file(WRITE "${work}/changed.bid" [=[var calc=import("calc");
var main()=>print(calc.add(2.0,0.5));
]=])
invoke(1 "bnd_" "${BID}" build -O2 --link "calc shim.cpp" --link libcalc.a --cxx changed.bid -o stale)

# Direct C binding plus optional C17 header verification.
file(WRITE "${work}/api.h" [=[#include <stdint.h>
void save(const char *text);
int64_t load(void);
]=])
file(WRITE "${work}/api.c" [=[#include "api.h"
static int64_t saved;
void save(const char *text) { saved = 3000000000LL + text[0]; }
int64_t load(void) { return saved; }
]=])
file(WRITE "${work}/api.bind" "save save void(str)\nload load i64() # inline comment\n")
invoke(0 "" "${BIND}" api.bind -o api.bid --header api.h --verify check.c)
invoke(0 "" cc -std=c17 -Werror -fsyntax-only check.c)
file(WRITE "${work}/capp.bid" [=[var api=import("api");
var main()=>{api.save("A"); print(api.load());}
]=])
invoke(0 "" "${BID}" build -O2 --link api.c capp.bid -o capp)
invoke(0 "^3000000065$" "${work}/capp")

# Wrong return types must fail using both C _Generic and C++ overload resolution.
file(WRITE "${work}/bad.bind" "load load i32()\n")
invoke(0 "" "${BIND}" bad.bind -o bad.bid --header api.h --verify bad.c)
invoke(1 "ABI mismatch" cc -std=c17 -fsyntax-only bad.c)
file(WRITE "${work}/bad.bind" "wrong calculator::add i32(f64,f64)\n")
invoke(0 "" "${BIND}" bad.bind -o bad.bid --header calculator.hpp --cpp bad.cpp)
invoke(1 "error" c++ -std=c++17 -fsyntax-only bad.cpp)

function(reject text expected)
    file(WRITE "${work}/invalid.bind" "${text}\n")
    invoke(1 "${expected}" "${BIND}" invalid.bind -o invalid.bid ${ARGN})
    if(EXISTS "${work}/invalid.bid")
        message(FATAL_ERROR "invalid input created a module")
    endif()
endfunction()
reject("if save i32()" "invalid Bid export")
reject("x bid_fail i32()" "reserved native symbol")
reject("x a i32()\nx b i32()" "duplicate Bid export")
reject("x a i32()\ny a f64()" "conflicting native signatures")
reject("x a i32(void)" "invalid native signature")
reject("x a i32() extra" "expected a Bid name")
reject("x foo::calc\" i32()" "invalid C[+][+] function name" --header a.hpp --cpp shim.cpp)
invoke(2 "invalid header path" "${BIND}" calculator.bind -o invalid.bid --header "x\".h" --cpp bad.cpp)
file(WRITE "${work}/kept.cpp" "original")
invoke(1 "refusing to overwrite" "${BIND}" calculator.bind -o fresh.bid --header a.hpp --cpp kept.cpp)
file(READ "${work}/kept.cpp" kept)
if(NOT kept STREQUAL "original" OR EXISTS "${work}/fresh.bid")
    message(FATAL_ERROR "a failed generation changed existing outputs")
endif()

file(REMOVE_RECURSE "${work}")
