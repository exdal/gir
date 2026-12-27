cmake_minimum_required(VERSION 3.28)
project(gir C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# CI turns this on, so a machine without Vulkan or a device fails instead of skipping test_vulkan
option(GIR_REQUIRE_VULKAN_TESTS "Fail when test_vulkan cannot build or finds no device" OFF)
option(GIR_REQUIRE_WEBGPU_TESTS "Fail when test_webgpu cannot build, finds no device or has no window to present to" OFF)
# the header-only C++23 API in bindings/cpp, off leaves a C-only build
option(GIR_BUILD_CPP "Add the gir_cpp and gir_cpp_webgpu targets and their tests, which need a C++23 compiler" ON)
option(GIR_BUILD_EXAMPLES "Build the examples in examples/, which fetch GLFW" OFF)

if(WIN32)
    set(GIR_OS_SOURCE src/base/gir_os_windows.c)
elseif(UNIX)
    set(GIR_OS_SOURCE src/base/gir_os_linux.c)
else()
    message(FATAL_ERROR "gir: unsupported platform")
endif()

if(MSVC)
    set(GIR_WARNINGS /W4)
    # tests check compile-time constants on purpose
    set(GIR_TEST_WARNINGS ${GIR_WARNINGS} /wd4127)
elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    set(GIR_WARNINGS -Wall -Wextra -Wpedantic)
    # tests cut long labels short on purpose, which gcc flags once inlining shows the buffer sizes
    set(GIR_TEST_WARNINGS ${GIR_WARNINGS} -Wno-format-truncation)
else()
    set(GIR_WARNINGS -Wall -Wextra -Wpedantic)
    set(GIR_TEST_WARNINGS ${GIR_WARNINGS})
endif()

add_library(gir STATIC
    src/base/gir_arena.c
    src/base/gir_array.c
    src/base/gir_assert.c
    src/base/gir_map.c
    src/base/gir_virtual_block.c
    src/ir/gir_access.c
    src/ir/gir_frontend.c
    src/ir/gir_geom.c
    src/ir/gir_ir.c
    src/ir/gir_module.c
    src/ir/gir_pass.c
    src/ir/gir_pipeline_state.c
    src/ir/gir_reflection.c
    src/compiler/gir_analysis.c
    src/compiler/gir_opt.c
    src/compiler/gir_program.c
    src/compiler/gir_schedule.c
    src/compiler/gir_shape.c
    src/compiler/gir_sync.c
    src/exec/gir_context.c
    src/exec/gir_execute.c
    ${GIR_OS_SOURCE}
    )
target_include_directories(gir PUBLIC include PRIVATE src)
target_compile_options(gir PRIVATE ${GIR_WARNINGS})
if(UNIX)
    # the OS layer's mutex and threads
    find_package(Threads REQUIRED)
    target_link_libraries(gir PUBLIC Threads::Threads)
endif()
if(EMSCRIPTEN)
    # the compiler overflows the default stack of 64 KiB
    target_link_options(gir PUBLIC -sSTACK_SIZE=1MB -sALLOW_MEMORY_GROWTH=1)
endif()

if(NOT EMSCRIPTEN)
    add_library(gir_vulkan STATIC
        src/drivers/vulkan/gir_vulkan_context.c
        src/drivers/vulkan/gir_vulkan_descriptor.c
        src/drivers/vulkan/gir_vulkan_driver.c
        src/drivers/vulkan/gir_vulkan_memory.c
        src/drivers/vulkan/gir_vulkan_pipeline.c
        src/drivers/vulkan/gir_vulkan_rendering.c
        src/drivers/vulkan/gir_vulkan_swapchain.c
        src/drivers/vulkan/gir_vulkan_acceleration.c
        src/drivers/vulkan/gir_vulkan_translate.c
        )
    target_include_directories(gir_vulkan PUBLIC third_party/vulkan-headers/include PRIVATE src)
    target_link_libraries(gir_vulkan PUBLIC gir)
    target_compile_options(gir_vulkan PRIVATE ${GIR_WARNINGS})
endif()

# the webgpu.h of the implementation the application links, where it differs from the standard one
set(GIR_WEBGPU_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/webgpu-headers/include
    CACHE PATH "Directory that webgpu/webgpu.h is included from")

add_library(gir_webgpu STATIC
    src/drivers/webgpu/gir_webgpu_context.c
    src/drivers/webgpu/gir_webgpu_driver.c
    src/drivers/webgpu/gir_webgpu_memory.c
    src/drivers/webgpu/gir_webgpu_pipeline.c
    src/drivers/webgpu/gir_webgpu_rendering.c
    src/drivers/webgpu/gir_webgpu_swapchain.c
    src/drivers/webgpu/gir_webgpu_transfer.c
    src/drivers/webgpu/gir_webgpu_translate.c
    src/drivers/webgpu/gir_wgsl.c
    )
target_include_directories(gir_webgpu PRIVATE src)
if(EMSCRIPTEN)
    # Dawn's port is the browser's implementation, and brings its own webgpu.h
    target_compile_options(gir_webgpu PUBLIC --use-port=emdawnwebgpu)
    # the port is C++ inside, which emcc only links when told to
    target_link_options(gir_webgpu PUBLIC --use-port=emdawnwebgpu -sDEFAULT_TO_CXX)
else()
    target_include_directories(gir_webgpu PUBLIC ${GIR_WEBGPU_INCLUDE_DIR})
endif()
target_link_libraries(gir_webgpu PUBLIC gir)
target_compile_options(gir_webgpu PRIVATE ${GIR_WARNINGS})

if(GIR_BUILD_CPP)
    enable_language(CXX)
    # no C++ modules, so skip the scan that needs clang-scan-deps
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        set(GIR_CPP_TEST_WARNINGS /W4 /wd4127)
    else()
        set(GIR_CPP_TEST_WARNINGS -Wall -Wextra -Wpedantic)
    endif()

    # the same headers over one driver each, a program that uses both links both
    if(NOT EMSCRIPTEN)
        add_library(gir_cpp INTERFACE)
        add_library(gir::cpp ALIAS gir_cpp)
        target_include_directories(gir_cpp INTERFACE bindings/cpp/include)
        target_link_libraries(gir_cpp INTERFACE gir gir_vulkan)
        target_compile_features(gir_cpp INTERFACE cxx_std_23)
    endif()

    add_library(gir_cpp_webgpu INTERFACE)
    add_library(gir::cpp_webgpu ALIAS gir_cpp_webgpu)
    target_include_directories(gir_cpp_webgpu INTERFACE bindings/cpp/include)
    target_link_libraries(gir_cpp_webgpu INTERFACE gir gir_webgpu)
    target_compile_features(gir_cpp_webgpu INTERFACE cxx_std_23)
endif()

enable_testing()
foreach(name test_foundation test_module test_ir test_access test_pass test_opt test_execute test_sync test_schedule test_multiqueue test_virtual_block test_plan test_context test_frontend test_reflection)
    add_executable(${name} tests/${name}.c)
    target_include_directories(${name} PRIVATE src)
    target_link_libraries(${name} PRIVATE gir)
    target_compile_options(${name} PRIVATE ${GIR_TEST_WARNINGS})
    add_test(NAME ${name} COMMAND ${name})
endforeach()

if(GIR_BUILD_CPP)
    # every public header compiles on its own, and the API test compiles a call to every method
    function(gir_add_cpp_header_test name api)
        set(sources bindings/cpp/tests/test_cpp_api.cpp)
        foreach(header allocator base context driver generated gir module pipeline types ${ARGN})
            set(header_test ${CMAKE_CURRENT_BINARY_DIR}/cpp_headers/${header}.cpp)
            file(CONFIGURE OUTPUT ${header_test} CONTENT "#include <gir/${header}.hpp>\n")
            list(APPEND sources ${header_test})
        endforeach()
        add_library(${name} OBJECT ${sources})
        target_link_libraries(${name} PRIVATE ${api})
        target_compile_options(${name} PRIVATE ${GIR_CPP_TEST_WARNINGS})
    endfunction()

    if(NOT EMSCRIPTEN)
        gir_add_cpp_header_test(test_cpp_headers gir_cpp generated_vulkan vulkan)
    endif()
    gir_add_cpp_header_test(test_cpp_webgpu_headers gir_cpp_webgpu webgpu)
endif()

find_package(Vulkan COMPONENTS glslc)
if(Vulkan_FOUND AND Vulkan_glslc_FOUND)
    file(GLOB GIR_TEST_SHADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.comp ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.vert ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.frag ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.task ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.mesh ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.rgen ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.rmiss ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.rchit ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.rint ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/*.rcall)
    set(GIR_TEST_SPIRV)
    foreach(shader ${GIR_TEST_SHADERS})
        get_filename_component(shader_name ${shader} NAME)
        set(spirv ${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader_name}.spv)
        # Vulkan 1.1 devices only take SPIR-V 1.3, and LocalSizeId needs SPIR-V 1.5
        if(shader_name MATCHES "^add_spec")
            set(shader_env vulkan1.3)
        elseif(shader_name MATCHES "^(ray_query|rt|cells)")
            # GL_EXT_ray_query, GL_EXT_ray_tracing and GL_EXT_mesh_shader need SPIR-V 1.4
            set(shader_env vulkan1.2)
        else()
            set(shader_env vulkan1.1)
        endif()
        add_custom_command(
            OUTPUT ${spirv}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
            COMMAND Vulkan::glslc --target-env=${shader_env} -o ${spirv} ${shader}
            DEPENDS ${shader}
            VERBATIM)
        list(APPEND GIR_TEST_SPIRV ${spirv})
    endforeach()
    add_custom_target(test_vulkan_shaders DEPENDS ${GIR_TEST_SPIRV})

    add_executable(test_vulkan tests/test_vulkan.c)
    add_dependencies(test_vulkan test_vulkan_shaders)
    target_compile_definitions(test_vulkan PRIVATE _CRT_SECURE_NO_WARNINGS GIR_TEST_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders")
    target_include_directories(test_vulkan PRIVATE src)
    target_link_libraries(test_vulkan PRIVATE gir_vulkan gir Vulkan::Vulkan)
    target_compile_options(test_vulkan PRIVATE ${GIR_TEST_WARNINGS})
    add_test(NAME test_vulkan COMMAND test_vulkan)
    # an acquire that never returns would otherwise hang the run
    set_tests_properties(test_vulkan PROPERTIES TIMEOUT 120)
    if(GIR_REQUIRE_VULKAN_TESTS)
        set_tests_properties(test_vulkan PROPERTIES FAIL_REGULAR_EXPRESSION "SKIP:")
    endif()

    if(GIR_BUILD_CPP)
        # the allocator test allocates from several threads
        find_package(Threads REQUIRED)
        add_executable(test_cpp bindings/cpp/tests/test_cpp.cpp)
        add_dependencies(test_cpp test_vulkan_shaders)
        target_compile_definitions(test_cpp PRIVATE GIR_TEST_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders")
        target_link_libraries(test_cpp PRIVATE gir_cpp test_cpp_headers Vulkan::Vulkan Threads::Threads)
        target_compile_options(test_cpp PRIVATE ${GIR_CPP_TEST_WARNINGS})
        add_test(NAME test_cpp COMMAND test_cpp)
        set_tests_properties(test_cpp PROPERTIES TIMEOUT 120)
        if(GIR_REQUIRE_VULKAN_TESTS)
            set_tests_properties(test_cpp PROPERTIES FAIL_REGULAR_EXPRESSION "SKIP:")
        endif()
    endif()
elseif(GIR_REQUIRE_VULKAN_TESTS)
    message(FATAL_ERROR "Vulkan or glslc not found, and GIR_REQUIRE_VULKAN_TESTS is on")
else()
    message(STATUS "Vulkan or glslc not found, skipping test_vulkan")
endif()

# wgpu-native is the implementation the tests run on
find_library(GIR_WGPU_NATIVE_LIBRARY wgpu_native)
if(GIR_WGPU_NATIVE_LIBRARY)
    add_executable(test_webgpu tests/test_webgpu.c)
    target_include_directories(test_webgpu PRIVATE src)
    # libX11 is loaded as the test runs
    target_link_libraries(test_webgpu PRIVATE gir_webgpu gir ${GIR_WGPU_NATIVE_LIBRARY} ${CMAKE_DL_LIBS})
    target_compile_options(test_webgpu PRIVATE ${GIR_TEST_WARNINGS})
    add_test(NAME test_webgpu COMMAND test_webgpu)
    set(GIR_WEBGPU_TESTS test_webgpu)

    if(GIR_BUILD_CPP)
        add_executable(test_cpp_webgpu bindings/cpp/tests/test_cpp_webgpu.cpp)
        target_link_libraries(test_cpp_webgpu PRIVATE gir_cpp_webgpu test_cpp_webgpu_headers ${GIR_WGPU_NATIVE_LIBRARY})
        target_compile_options(test_cpp_webgpu PRIVATE ${GIR_CPP_TEST_WARNINGS})
        add_test(NAME test_cpp_webgpu COMMAND test_cpp_webgpu)
        list(APPEND GIR_WEBGPU_TESTS test_cpp_webgpu)
    endif()

    set_tests_properties(${GIR_WEBGPU_TESTS} PROPERTIES TIMEOUT 120)
    if(GIR_REQUIRE_WEBGPU_TESTS)
        set_tests_properties(${GIR_WEBGPU_TESTS} PROPERTIES FAIL_REGULAR_EXPRESSION "SKIP:")
    else()
        # without a device CTest reports them as skipped, not as passed
        set_tests_properties(${GIR_WEBGPU_TESTS} PROPERTIES SKIP_RETURN_CODE 77)
    endif()
elseif(GIR_REQUIRE_WEBGPU_TESTS)
    message(FATAL_ERROR "wgpu-native not found, and GIR_REQUIRE_WEBGPU_TESTS is on")
else()
    message(STATUS "wgpu-native not found, skipping test_webgpu")
endif()

if(GIR_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
