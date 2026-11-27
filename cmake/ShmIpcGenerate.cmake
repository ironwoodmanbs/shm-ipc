# Generate a device-owned interface outside the library source tree:
# shm_ipc_generate_interface(device_rpc IDL /path/to/device.shm)
# Link device_rpc from the consuming firmware/application target.
function(shm_ipc_generate_interface target)
    cmake_parse_arguments(IPC "" "IDL;OUTPUT_DIRECTORY;GENERATOR_EXECUTABLE" "" ${ARGN})
    if(IPC_UNPARSED_ARGUMENTS OR NOT IPC_IDL)
        message(FATAL_ERROR "Usage: shm_ipc_generate_interface(target IDL file [OUTPUT_DIRECTORY dir] [GENERATOR_EXECUTABLE host_tool])")
    endif()
    if(TARGET "${target}")
        message(FATAL_ERROR "Target already exists: ${target}")
    endif()
    get_filename_component(idl "${IPC_IDL}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${idl}" OR IS_DIRECTORY "${idl}")
        message(FATAL_ERROR "Device IDL does not exist: ${idl}")
    endif()
    if(IPC_OUTPUT_DIRECTORY)
        get_filename_component(output "${IPC_OUTPUT_DIRECTORY}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    else()
        set(output "${CMAKE_CURRENT_BINARY_DIR}/${target}_generated")
    endif()
    string(FIND "${output}/" "${CMAKE_BINARY_DIR}/" inside_build)
    if(NOT inside_build EQUAL 0)
        message(FATAL_ERROR "Generated device files must be inside the consuming build directory")
    endif()

    set(dependency "")
    if(IPC_GENERATOR_EXECUTABLE)
        set(generator "${IPC_GENERATOR_EXECUTABLE}")
    elseif(SHM_IPC_GENERATOR_EXECUTABLE)
        set(generator "${SHM_IPC_GENERATOR_EXECUTABLE}")
    elseif(TARGET shm_ipc_gen AND NOT CMAKE_CROSSCOMPILING)
        set(generator "$<TARGET_FILE:shm_ipc_gen>")
        set(dependency shm_ipc_gen)
    else()
        message(FATAL_ERROR "Interface generation requires a native shm_ipc_gen. Enable SHM_IPC_BUILD_GENERATOR for native builds or set SHM_IPC_GENERATOR_EXECUTABLE for cross-builds.")
    endif()
    if(NOT dependency)
        get_filename_component(generator "${generator}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if(NOT EXISTS "${generator}" OR IS_DIRECTORY "${generator}")
            message(FATAL_ERROR "Native IPC generator does not exist: ${generator}")
        endif()
        set(dependency "${generator}")
    endif()

    set(files
        "${output}/include/shm_ipc_function_ids.h"
        "${output}/include/shm_ipc_interface.h"
        "${output}/include/shm_ipc_schema.h"
        "${output}/source/shm_ipc_interface.c")
    add_custom_command(OUTPUT ${files}
        COMMAND "${generator}" "${idl}" --output "${output}"
        COMMAND "${CMAKE_COMMAND}" -E touch ${files}
        DEPENDS "${idl}" ${dependency}
        COMMENT "Generating ${target} from its device IDL"
        VERBATIM)
    add_library("${target}" STATIC ${files})
    target_include_directories("${target}" PUBLIC "${output}/include")
    target_link_libraries("${target}" PUBLIC shm_ipc::core)
    set_target_properties("${target}" PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED YES C_EXTENSIONS NO
        SHM_IPC_GENERATED_INCLUDE_DIRECTORY "${output}/include")
    set("${target}_GENERATED_INCLUDE_DIRECTORY" "${output}/include" PARENT_SCOPE)
endfunction()

# Select outgoing interfaces once, after generating the target. Declarations,
# explicit-transport clients and dispatchers remain available for both roles.
# With no selection the generator includes IDL-name clients for all interfaces.
# This permits the peer to implement an incoming operation under its IDL name
# without colliding with that operation's outgoing client at link time.
function(shm_ipc_set_client_interfaces target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "Unknown generated IPC target: ${target}")
    endif()
    get_target_property(selected "${target}" SHM_IPC_CLIENT_INTERFACES_SELECTED)
    if(selected)
        message(FATAL_ERROR "Client interfaces already selected for ${target}")
    endif()
    target_compile_definitions("${target}" PRIVATE SHM_IPC_SELECT_CLIENT_INTERFACES)
    foreach(interface IN LISTS ARGN)
        if(NOT interface MATCHES "^[A-Za-z][A-Za-z0-9_]*$")
            message(FATAL_ERROR "Invalid IPC interface name: ${interface}")
        endif()
        target_compile_definitions("${target}" PRIVATE "SHM_IPC_CLIENT_${interface}")
    endforeach()
    set_target_properties("${target}" PROPERTIES SHM_IPC_CLIENT_INTERFACES_SELECTED TRUE)
endfunction()

# Optional Linux correctness probe, using a separately generated device schema.
function(shm_ipc_add_probe target interface_target)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT TARGET "${interface_target}")
        message(FATAL_ERROR "shm_ipc_add_probe requires Linux and a generated interface target")
    endif()
    get_target_property(library_root shared_memory_ipc SHM_IPC_SOURCE_DIRECTORY)
    add_executable("${target}" "${library_root}/platform/linux/shm_ipc_probe.c")
    target_link_libraries("${target}" PRIVATE "${interface_target}")
    set_target_properties("${target}" PROPERTIES
        C_STANDARD 99 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
endfunction()

# i.MX6SX/FreeRTOS: enable project-local virtqueue LMEM guards on the firmware
# executable. The consumer provides the RPMsg-Lite, HAL and CMSIS include paths.
function(shm_ipc_enable_imx6sx_cache target)
    if(NOT TARGET "${target}" OR NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "i.MX6SX cache guards require a firmware target and GNU-compatible linker")
    endif()
    get_target_property(library_root shared_memory_ipc SHM_IPC_SOURCE_DIRECTORY)
    target_sources("${target}" PRIVATE "${library_root}/platform/imx6sx_m4/shm_ipc_virtqueue_cache.c")
    target_include_directories("${target}" PRIVATE "${library_root}/platform/imx6sx_m4")
    foreach(fn virtqueue_get_available_buffer virtqueue_get_buffer
        virtqueue_get_buffer_length virtqueue_get_desc_size virtqueue_add_consumed_buffer
        virtqueue_add_buffer virtqueue_fill_avail_buffers virtqueue_fill_used_buffers
        virtqueue_enable_cb virtqueue_disable_cb virtqueue_kick vq_ring_init)
        set_property(TARGET "${target}" APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--wrap=${fn}")
    endforeach()
endfunction()
