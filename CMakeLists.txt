cmake_minimum_required(VERSION 3.20)
project(bid VERSION 0.5.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(LLVM REQUIRED CONFIG)
if(NOT LLVM_VERSION_MAJOR EQUAL 18)
    message(FATAL_ERROR "LLVM 18 is required; found ${LLVM_PACKAGE_VERSION}")
endif()
message(STATUS "Using LLVM ${LLVM_PACKAGE_VERSION}")

add_library(runtime_objects OBJECT
    runtime/core.c runtime/thread.c runtime/collections.c runtime/math.c runtime/test.c
    runtime/text.c runtime/platform.c runtime/async_net.c runtime/ffi.c)
set_target_properties(runtime_objects PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(runtime_objects PRIVATE _POSIX_C_SOURCE=200809L _XOPEN_SOURCE=700)
add_library(bidrt STATIC $<TARGET_OBJECTS:runtime_objects>)
add_library(bidrt_shared SHARED $<TARGET_OBJECTS:runtime_objects>)
set_target_properties(bidrt_shared PROPERTIES OUTPUT_NAME bidrt)
target_link_libraries(bidrt_shared PRIVATE m Threads::Threads ${CMAKE_DL_LIBS})
add_custom_command(OUTPUT runtime_archive.h
    COMMAND ${CMAKE_COMMAND} "-DINPUT=$<TARGET_FILE:bidrt>" "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/runtime_archive.h"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
    DEPENDS bidrt cmake/embed.cmake VERBATIM)

add_executable(bid-bind src/bind.c src/lexer.c src/source.c src/native_abi.c)
target_compile_definitions(bid-bind PRIVATE _POSIX_C_SOURCE=200809L _XOPEN_SOURCE=700)

add_executable(bid
    runtime_archive.h $<TARGET_OBJECTS:runtime_objects> src/library.c src/worker.c
    src/main.c src/cli.c src/driver.c src/linux_link.c src/win_link.c src/native.c src/native_abi.c
    src/source.c src/lexer.c src/parser.c src/package.c src/syntax_cache.c src/module.c src/sema.c src/memory_plan.c src/constant.c
    src/codegen.c src/backend.c src/bitcode.c src/cache.c)
target_compile_definitions(bid PRIVATE BID_VERSION="${PROJECT_VERSION}"
    BID_LLVM_VERSION="${LLVM_PACKAGE_VERSION}" _POSIX_C_SOURCE=200809L _XOPEN_SOURCE=700)
target_include_directories(bid PRIVATE src runtime ${CMAKE_CURRENT_BINARY_DIR} ${LLVM_INCLUDE_DIRS})
separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND "${LLVM_DEFINITIONS}")
target_compile_options(bid PRIVATE ${LLVM_DEFINITIONS_LIST})
if(TARGET LLVM AND LLVM_LINK_LLVM_DYLIB)
    target_link_libraries(bid PRIVATE LLVM)
else()
    llvm_map_components_to_libnames(LLVM_LIBS core analysis support native mcjit passes irreader bitreader bitwriter linker)
    target_link_libraries(bid PRIVATE ${LLVM_LIBS})
endif()
# LLVM libraries are implemented in C++; use the C++ linker for their runtime.
set_target_properties(bid PROPERTIES LINKER_LANGUAGE CXX ENABLE_EXPORTS ON)
target_link_libraries(bid PRIVATE m Threads::Threads ${CMAKE_DL_LIBS})
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(runtime_objects PRIVATE -Wall -Wextra -Wpedantic -ffunction-sections -fdata-sections)
    target_compile_options(bid-bind PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(bid PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS bidrt bidrt_shared DESTINATION lib)
install(TARGETS bid bid-bind RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
