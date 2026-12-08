cmake_minimum_required(VERSION 3.28)
project(gir C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(WIN32)
    set(GIR_OS_SOURCE src/gir_os_windows.c)
elseif(UNIX)
    set(GIR_OS_SOURCE src/gir_os_linux.c)
else()
    message(FATAL_ERROR "gir: unsupported platform")
endif()

add_library(gir STATIC
    src/gir_arena.c
    src/gir_geom.c
    src/gir_ir.c
    src/gir_module.c
    src/gir_program.c
    src/gir_table.c
    src/gir_vec.c
    ${GIR_OS_SOURCE}
    )
target_include_directories(gir PUBLIC include)
target_compile_options(gir PRIVATE -Wall -Wextra)

add_executable(gir-demo examples/demo.c)
target_include_directories(gir-demo PRIVATE src)
target_link_libraries(gir-demo PRIVATE gir)
target_compile_options(gir-demo PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME demo COMMAND gir-demo)
