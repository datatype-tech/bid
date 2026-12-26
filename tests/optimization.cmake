string(RANDOM LENGTH 10 ALPHABET abcdef0123456789 suffix)
set(work "${CMAKE_CURRENT_BINARY_DIR}/optimization-${suffix}")
file(MAKE_DIRECTORY "${work}")
set(ENV{BID_CACHE_DIR} "${work}/cache")
foreach(level IN ITEMS 0 1 2 3 s z)
    execute_process(COMMAND "${BID}" ir --cache-info "-O${level}" "${SOURCE}"
        RESULT_VARIABLE status OUTPUT_VARIABLE ir ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${status}" STREQUAL "0" OR NOT ir MATCHES "noinline optnone"
        OR NOT ir MATCHES "@bid[.]raw[(][^}]*alloca")
        message(FATAL_ERROR "failed to preserve raw at -O${level}: ${err}\n${ir}")
    endif()
    if(ir MATCHES "bid[.]paused" OR NOT ir MATCHES "cold [^}]*noinline"
        OR NOT ir MATCHES "call [^\n]*@bid[.]report[(]")
        message(FATAL_ERROR "disabled inlining was lost at -O${level}: ${ir}")
    endif()
    if(level STREQUAL "0")
        if(NOT ir MATCHES "minsize optsize" OR NOT ir MATCHES "@bid[.]fold[(][^}]*ret i32 %0"
            OR ir MATCHES "@bid[.]fold[(][^}]*alloca" OR NOT ir MATCHES "hot inlinehint"
            OR NOT ir MATCHES "noinline \"bid.opt\"=\"2\"")
            message(FATAL_ERROR "local levels were ignored: ${ir}")
        endif()
    elseif(NOT err MATCHES "syntax hit")
        message(FATAL_ERROR "missing syntax cache hit at -O${level}: ${err}")
    endif()
    execute_process(COMMAND "${BID}" run "-O${level}" "${SOURCE}"
        RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${status}" STREQUAL "0" OR NOT "${out}" STREQUAL "42")
        message(FATAL_ERROR "wrong result at -O${level}: ${out}${err}")
    endif()
endforeach()
file(REMOVE_RECURSE "${work}")
