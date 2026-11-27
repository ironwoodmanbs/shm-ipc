cmake_minimum_required(VERSION 3.10)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "Use a separate build directory: cmake -S . -B build")
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(shm_ipc VERSION 0.1.0 LANGUAGES C)
endif()

add_library(shared_memory_ipc STATIC
    source/shm_ipc_client.c
    source/shm_ipc_runtime.c
    source/shm_ipc_pool.c
    source/shm_ipc_protocol.c
    source/shm_ipc_pending.c
    source/shm_ipc_ring.c)
add_library(shm_ipc::core ALIAS shared_memory_ipc)
target_include_directories(shared_memory_ipc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(shared_memory_ipc PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED YES C_EXTENSIONS NO
    SHM_IPC_SOURCE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

if(CMAKE_CROSSCOMPILING)
    set(_shm_ipc_generator_default OFF)
else()
    set(_shm_ipc_generator_default ON)
endif()
option(SHM_IPC_BUILD_GENERATOR "Build the C99 generator for this build host" ${_shm_ipc_generator_default})
set(SHM_IPC_GENERATOR_EXECUTABLE "" CACHE FILEPATH
    "Prebuilt native shm_ipc_gen executable for cross-compiling consumers")
if(SHM_IPC_BUILD_GENERATOR)
    add_subdirectory(tools)
endif()

# Consumers supply their own IDL; the core library has no device interface.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ShmIpcGenerate.cmake")

# Local checks are deliberately optional and are not distributed with the library.
option(SHM_IPC_BUILD_LOCAL_TESTS "Build tests available only in this local checkout" OFF)
if(SHM_IPC_BUILD_LOCAL_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    include(CTest)
    enable_testing()
    add_subdirectory(tests)
endif()
