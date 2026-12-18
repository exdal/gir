cmake_minimum_required(VERSION 3.28)
project(gir C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(WIN32)
    set(GIR_OS_SOURCE src/base/gir_os_windows.c)
elseif(UNIX)
    set(GIR_OS_SOURCE src/base/gir_os_linux.c)
else()
    message(FATAL_ERROR "gir: unsupported platform")
endif()

if(MSVC)
    set(GIR_WARNINGS /W4)
else()
    set(GIR_WARNINGS -Wall -Wextra -Wpedantic)
endif()

add_library(gir STATIC
    src/base/gir_arena.c
    src/base/gir_array.c
    src/base/gir_assert.c
    src/base/gir_map.c
    src/base/gir_virtual_block.c
    src/ir/gir_access.c
    src/ir/gir_geom.c
    src/ir/gir_ir.c
    src/ir/gir_module.c
    src/ir/gir_pass.c
    src/ir/gir_pipeline_state.c
    src/compiler/gir_analysis.c
    src/compiler/gir_opt.c
    src/compiler/gir_program.c
    src/compiler/gir_schedule.c
    src/compiler/gir_sync.c
    src/exec/gir_execute.c
    ${GIR_OS_SOURCE}
    )
target_include_directories(gir PUBLIC include PRIVATE src)
target_compile_options(gir PRIVATE ${GIR_WARNINGS})

add_library(gir_vulkan STATIC
    src/drivers/vulkan/gir_vulkan_context.c
    src/drivers/vulkan/gir_vulkan_driver.c
    src/drivers/vulkan/gir_vulkan_memory.c
    src/drivers/vulkan/gir_vulkan_pipeline.c
    src/drivers/vulkan/gir_vulkan_translate.c
    )
target_include_directories(gir_vulkan PUBLIC third_party/vulkan-headers/include PRIVATE src)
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
