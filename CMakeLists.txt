cmake_minimum_required(VERSION 3.28)
project(gir C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(WIN32)
    set(GIR_OS_SOURCE src/gir_os_windows.c)
elseif(UNIX)
    set(GIR_OS_SOURCE src/gir_os_linux.c)
else()
    message(FATAL_ERROR "gir: unsupported platform")
endif()

if(MSVC)
    set(GIR_WARNINGS /W4)
else()
    set(GIR_WARNINGS -Wall -Wextra -Wpedantic)
endif()

add_library(gir STATIC
    src/gir_access.c
    src/gir_analysis.c
    src/gir_arena.c
    src/gir_assert.c
    src/gir_array.c
    src/gir_geom.c
    src/gir_execute.c
    src/gir_ir.c
    src/gir_map.c
    src/gir_module.c
    src/gir_opt.c
    src/gir_pass.c
    src/gir_pipeline_state.c
    src/gir_program.c
    src/gir_schedule.c
    src/gir_sync.c
    src/gir_virtual_block.c
    ${GIR_OS_SOURCE}
    )
target_include_directories(gir PUBLIC include)
target_compile_options(gir PRIVATE ${GIR_WARNINGS})

add_library(gir_vulkan STATIC
    src/gir_vulkan_context.c
    src/gir_vulkan_driver.c
    src/gir_vulkan_memory.c
    src/gir_vulkan_translate.c
    )
target_include_directories(gir_vulkan PUBLIC third_party/vulkan-headers/include)
target_link_libraries(gir_vulkan PUBLIC gir)
target_compile_options(gir_vulkan PRIVATE ${GIR_WARNINGS})

enable_testing()
foreach(name test_foundation test_module test_ir test_access test_pass test_control test_opt test_execute test_sync test_schedule test_multiqueue test_virtual_block)
    add_executable(${name} tests/${name}.c)
    target_include_directories(${name} PRIVATE src)
    target_link_libraries(${name} PRIVATE gir)
    target_compile_options(${name} PRIVATE ${GIR_WARNINGS})
    add_test(NAME ${name} COMMAND ${name})
endforeach()
