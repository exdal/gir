find_program(GIR_SLANGC slangc HINTS $ENV{VULKAN_SDK}/Bin $ENV{VULKAN_SDK}/bin)

# the others open a window and draw with Vulkan
if(EMSCRIPTEN)
    add_subdirectory(web)

    return()
endif()

include(FetchContent)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(glfw)

find_package(Vulkan REQUIRED COMPONENTS glslc)

set(GIR_GLSL_EXTENSIONS .vert .frag .comp .geom .tesc .tese .mesh .task .rgen .rmiss .rchit .rahit .rint .rcall)

# compiles each shader to <example binary dir>/shaders/<file>.spv, and defines GIR_EXAMPLE_SHADER_DIR
function(gir_example_shaders target)
    set(shader_dir ${CMAKE_CURRENT_BINARY_DIR}/shaders)
    set(spirv_files)
    foreach(shader ${ARGN})
        get_filename_component(shader_path ${shader} ABSOLUTE)
        get_filename_component(shader_name ${shader} NAME)
        get_filename_component(shader_ext ${shader} LAST_EXT)
        set(spirv ${shader_dir}/${shader_name}.spv)
        if(shader_ext STREQUAL ".slang")
            if(NOT GIR_SLANGC)
                message(FATAL_ERROR "${shader} needs slangc, set GIR_SLANGC or VULKAN_SDK")
            endif()
            # one file holds every entry point, named as in the source
            add_custom_command(
                OUTPUT ${spirv}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${shader_dir}
                COMMAND ${GIR_SLANGC} ${shader_path} -target spirv -profile spirv_1_6 -fvk-use-entrypoint-name -o ${spirv}
                DEPENDS ${shader_path}
                VERBATIM)
        elseif(shader_ext IN_LIST GIR_GLSL_EXTENSIONS)
            set(depfile ${spirv}.d)
            set(depfile_args)
            # the depfile format is only known to ninja and makefiles
            if(CMAKE_GENERATOR MATCHES "Ninja|Makefiles")
                set(depfile_args DEPFILE ${depfile})
            endif()
            add_custom_command(
                OUTPUT ${spirv}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${shader_dir}
                COMMAND Vulkan::glslc --target-env=vulkan1.3 -MD -MF ${depfile} -o ${spirv} ${shader_path}
                DEPENDS ${shader_path}
                ${depfile_args}
                VERBATIM)
        else()
            message(FATAL_ERROR "gir_example_shaders: unknown shader extension of ${shader}")
        endif()
        list(APPEND spirv_files ${spirv})
    endforeach()
    add_custom_target(${target}_shaders DEPENDS ${spirv_files})
    add_dependencies(${target} ${target}_shaders)
    target_compile_definitions(${target} PRIVATE GIR_EXAMPLE_SHADER_DIR="${shader_dir}")
endfunction()

add_library(example_common STATIC common/example.c)
target_include_directories(example_common PUBLIC common)
target_link_libraries(example_common PUBLIC gir_vulkan gir glfw Vulkan::Vulkan)
target_compile_options(example_common PRIVATE ${GIR_WARNINGS})
if(WIN32)
    target_compile_definitions(example_common PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# gir_add_example(name SOURCES a.c ... SHADERS a.vert b.slang ...), paths relative to the caller
function(gir_add_example name)
    cmake_parse_arguments(ARG "" "" "SOURCES;SHADERS" ${ARGN})
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE example_common gir_vulkan gir glfw Vulkan::Vulkan)
    target_compile_options(${name} PRIVATE ${GIR_WARNINGS})
    if(WIN32)
        target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    gir_example_shaders(${name} ${ARG_SHADERS})
endfunction()

add_subdirectory(triangle)
