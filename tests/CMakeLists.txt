find_program(LLVM_LLI NAMES lli-18 lli HINTS ${LLVM_TOOLS_BINARY_DIR} REQUIRED)

function(ir_case name file status)
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND}
        "-DBID=$<TARGET_FILE:bid>" "-DLLI=${LLVM_LLI}" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${file}"
        "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/${name}.ll" "-DEXPECTED=${status}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/run_ir.cmake")
endfunction()

function(reject_case name diagnostic)
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND}
        "-DBID=$<TARGET_FILE:bid>" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${name}.bid"
        "-DDIAGNOSTIC=${diagnostic}" -P "${CMAKE_CURRENT_SOURCE_DIR}/reject_object.cmake")
endfunction()

function(program_case name file status expected)
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND}
        "-DBID=$<TARGET_FILE:bid>" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/${file}"
        "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/${name} app" "-DSTATUS=${status}"
        "-DEXPECTED=${expected}" -P "${CMAKE_CURRENT_SOURCE_DIR}/run_program.cmake")
endfunction()

ir_case(compile_expression ../examples/main.bid 20)
ir_case(constructor ../examples/constructor.bid 42)
ir_case(constructor_default constructor_default.bid 17)
ir_case(ternary_true ternary_true.bid 42)
ir_case(ternary_false_nested ternary_false_nested.bid 17)
ir_case(ternary_nested_condition ternary_nested_condition.bid 23)
ir_case(ternary_lazy ternary_lazy.bid 19)

reject_case(constructor_bad_args "constructor argument count mismatch")
reject_case(constructor_unknown_field "unknown field in init")
reject_case(ternary_bad_condition "conditional requires a bool condition")
reject_case(ternary_bad_types "conditional branches must have the same type")
reject_case(ternary_missing_colon "expected ':'")
reject_case(invalid "expected expression")

program_case(hello ../examples/hello.bid 0 "Hello, Bid!\n")
program_case(inheritance ../examples/inheritance.bid 0 "base meter\nmeter: 41 + 1 = 42\n")
program_case(derived derived.bid 0 "7 42 42\n")
program_case(annotations ../examples/annotations.bid 0 "start hello, Bid\nscore: 42\n")
program_case(macros macros.bid 42 "1 yes 42 false 5 2147483648\n")
program_case(optimization optimization.bid 0 "42")
add_test(NAME function_levels COMMAND ${CMAKE_COMMAND} "-DBID=$<TARGET_FILE:bid>"
    "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/optimization.bid" -P "${CMAKE_CURRENT_SOURCE_DIR}/optimization.cmake")
program_case(closures ../examples/closures.bid 0 "11 42 12\n42 32 3\n")
program_case(nested ../examples/nested.bid 0 "count: 1 2 0 1\n")
program_case(callables callables.bid 42 "Hello, Bid!\n3.5 5 3\n")
program_case(modules ../examples/modules/main.bid 0 "animal: Milo says hello!\n")
program_case(arrays ../examples/arrays.bid 0 "2 5 7 \n4 items, 17 -> 21\nHello!\nBid!\n")
program_case(counter ../examples/counter.bid 0 "4 / 1\n6 / 2\n8 / 3\ntotal = 11\n")
program_case(functions ../examples/functions.bid 0 "你好，Bid！\n1! = 1\n2! = 2\n3! = 6\n4! = 24\n5! = 120\n42, 2.5, true\n")
program_case(recursion_example ../examples/recursion.bid 0 "6! = 720\nF(10) = 55, 55\neven(10) = true\n")
program_case(flow flow.bid 11 "100 11 true 1\n")
program_case(switch switch.bid 0 "negative zero other 332\n")
program_case(objects objects.bid 21 "21 42 -2 11\n")
program_case(printing printing.bid 0 "中文🙂 3 {true} 100% %d %s {num}\n")

program_case(interfaces ../examples/interfaces.bid 0 "0 1 10 10 11 42 43\n")
program_case(multiple ../examples/multiple.bid 0 "21 43 41 1 22 23\n23 24 23\n")
program_case(references ../examples/references.bid 0 "2 3 42 43\n2 passed, 0 failed\n")
program_case(workers ../examples/workers.bid 0 "10 terms, total = 110\n")
program_case(scalars scalars.bid 0 "255 🙂 \\0 null\n")
program_case(numeric_promotion numeric_promotion.bid 0 "3 3 9 7 0.5\n")
program_case(automatic_memory automatic_memory.bid 0 "")
program_case(async_errors async.bid 0 "")
program_case(math math.bid 0 "")
program_case(collections collections.bid 0 "a1b2 done\n")
program_case(root_calls root_calls/main.bid 42 "")

add_test(NAME bind COMMAND ${CMAKE_COMMAND} "-DBIND=$<TARGET_FILE:bid-bind>" "-DBID=$<TARGET_FILE:bid>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/bind.cmake")

foreach(script IN ITEMS windows_link native bitcode diagnostics memory_plan artifact_cache incremental advanced execution_modes cli module_graph cache platform text numbers packages ffi ranges recursion)
    add_test(NAME ${script} COMMAND ${CMAKE_COMMAND} "-DBID=$<TARGET_FILE:bid>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/${script}.cmake")
endforeach()

foreach(case IN ITEMS targets shared linux_arm64 macos wasm)
    add_test(NAME ${case} COMMAND ${CMAKE_COMMAND} "-DBID=$<TARGET_FILE:bid>" "-DCASE=${case}"
        "-DLLVM_PREFIX=${LLVM_INSTALL_PREFIX}" -P "${CMAKE_CURRENT_SOURCE_DIR}/targets.cmake")
    set_tests_properties(${case} PROPERTIES SKIP_REGULAR_EXPRESSION "Target tools unavailable")
endforeach()

set_tests_properties(windows_link PROPERTIES SKIP_REGULAR_EXPRESSION "Windows fixtures unavailable")

function(network_case name source)
    set(loopback_source "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
    set(loopback_app "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    add_test(NAME ${name}_build COMMAND bid build --no-cache -O2 "${loopback_source}" -o "${loopback_app}")
    set_tests_properties(${name}_build PROPERTIES FIXTURES_SETUP ${name}_executable)
    add_test(NAME ${name}_native COMMAND "${loopback_app}")
    set_tests_properties(${name}_native PROPERTIES FIXTURES_REQUIRED ${name}_executable)
    add_test(NAME ${name}_jit COMMAND bid run --no-cache "${loopback_source}")
    add_test(NAME ${name}_wide COMMAND bid run --no-cache --num64 -O3 "${loopback_source}")
    set_tests_properties(${name}_native ${name}_jit ${name}_wide PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 15)
endfunction()
network_case(loopback loopback.bid)
network_case(async_net ../examples/async_net.bid)

get_property(bid_tests DIRECTORY PROPERTY TESTS)
set_tests_properties(${bid_tests} PROPERTIES ENVIRONMENT "BID_CACHE_DIR=${CMAKE_CURRENT_BINARY_DIR}/cache")

add_executable(async_driver async_driver.c)
target_include_directories(async_driver PRIVATE ../runtime)
target_link_libraries(async_driver PRIVATE bidrt m Threads::Threads ${CMAKE_DL_LIBS})
target_link_options(async_driver PRIVATE -Wl,--wrap=poll,--wrap=send,--wrap=recv,--wrap=__poll_chk,--wrap=__recv_chk)
add_test(NAME async_driver COMMAND async_driver)
set_tests_properties(async_driver PROPERTIES TIMEOUT 5)
