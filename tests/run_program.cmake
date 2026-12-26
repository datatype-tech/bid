function(assert_execution command expected_status expected_output)
    execute_process(COMMAND ${command} RESULT_VARIABLE status OUTPUT_VARIABLE out
        ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${status}" STREQUAL "${expected_status}" OR NOT "${out}" STREQUAL "${expected_output}")
        message(FATAL_ERROR "${command}\nExpected ${expected_status}: ${expected_output}\nGot ${status}: ${out}\n${err}")
    endif()
endfunction()

assert_execution("${BID};run;${SOURCE}" "${STATUS}" "${EXPECTED}")
execute_process(COMMAND "${BID}" build -O2 "${SOURCE}" -o "${OUTPUT}"
    RESULT_VARIABLE result ERROR_VARIABLE error TIMEOUT 10)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "build failed: ${error}")
endif()
assert_execution("${OUTPUT}" "${STATUS}" "${EXPECTED}")
