if(NOT GIR_SLANGC)
    message(FATAL_ERROR "the web example needs slangc, set GIR_SLANGC or VULKAN_SDK")
endif()

# the triangle example's shader, where Vulkan takes it as SPIR-V and WebGPU as WGSL
set(shader ${CMAKE_CURRENT_SOURCE_DIR}/../triangle/triangle.slang)
set(wgsl ${CMAKE_CURRENT_BINARY_DIR}/triangle.wgsl)
add_custom_command(
    OUTPUT ${wgsl}
    COMMAND ${GIR_SLANGC} ${shader} -target wgsl -o ${wgsl}
    DEPENDS ${shader}
    VERBATIM)

add_executable(web main.c ${wgsl})
set_target_properties(web PROPERTIES
    OUTPUT_NAME index
    SUFFIX .html
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shell.html;${wgsl}")
target_link_libraries(web PRIVATE gir_webgpu gir)
target_compile_options(web PRIVATE ${GIR_WARNINGS})
target_link_options(web PRIVATE
    --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/shell.html
    --embed-file ${wgsl}@/triangle.wgsl)
