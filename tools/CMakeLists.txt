cmake_minimum_required(VERSION 3.10)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(shm_ipc_tools C)
endif()

add_executable(shm_ipc_gen shm_ipc_gen.c)
set_target_properties(shm_ipc_gen PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(MSVC)
    target_compile_definitions(shm_ipc_gen PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(shm_ipc_gen PRIVATE /W4)
else()
    target_compile_options(shm_ipc_gen PRIVATE -Wall -Wextra -Wpedantic)
endif()
