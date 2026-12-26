set(app "${CMAKE_CURRENT_BINARY_DIR}/mode-test")
function(compare_modes path level)
    set(source "${CMAKE_CURRENT_LIST_DIR}/${path}.bid")
    execute_process(COMMAND "${BID}" run --no-cache "${level}" ${ARGN} "${source}"
        RESULT_VARIABLE jit_status OUTPUT_VARIABLE jit_output ERROR_VARIABLE jit_error TIMEOUT 10)
    if(NOT "${jit_status}" STREQUAL "0" OR NOT "${jit_error}" STREQUAL "")
        message(FATAL_ERROR "JIT ${path} ${level} ${ARGN}: ${jit_status} ${jit_error}")
    endif()
    execute_process(COMMAND "${BID}" build --no-cache "${level}" ${ARGN} "${source}" -o "${app}"
        RESULT_VARIABLE built ERROR_VARIABLE build_error TIMEOUT 10)
    if(NOT "${built}" STREQUAL "0")
        message(FATAL_ERROR "build ${path} ${level} ${ARGN}: ${build_error}")
    endif()
    execute_process(COMMAND "${app}" RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${status}" STREQUAL "${jit_status}" OR NOT out STREQUAL jit_output OR NOT err STREQUAL jit_error)
        message(FATAL_ERROR "${path} ${level} ${ARGN}: JIT '${jit_output}', native ${status} '${out}' ${err}")
    endif()
endfunction()

foreach(path IN ITEMS ../examples/interfaces ../examples/multiple ../examples/references
                      ../examples/workers collections math scalars automatic_memory)
    compare_modes("${path}" -O3 --num64)
    compare_modes("${path}" -Os)
endforeach()
