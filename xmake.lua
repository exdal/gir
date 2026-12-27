set_project("gir")
set_xmakever("3.0.0")

add_rules("mode.debug", "mode.release")
set_languages("gnu11")
set_warnings("allextra", "pedantic")

add_requires("vulkan-headers")

target("gir")
    set_kind("static")
    add_files("src/base/*.c|gir_os_*.c", "src/ir/*.c", "src/compiler/*.c", "src/exec/*.c")
    if is_plat("windows", "mingw") then
        add_files("src/base/gir_os_windows.c")
    else
        add_files("src/base/gir_os_linux.c")
        add_syslinks("pthread", {public = true})
    end
    add_includedirs("include", {public = true})
    add_includedirs("src")
    add_headerfiles("include/(gir/*.h)")
target_end()

target("gir_vulkan")
    set_kind("static")
    add_deps("gir")
    add_files("src/drivers/vulkan/*.c")
    add_includedirs("src")
    add_packages("vulkan-headers", {public = true})
target_end()

-- links no implementation of webgpu.h, which is the application's to choose
target("gir_webgpu")
    set_kind("static")
    add_deps("gir")
    add_files("src/drivers/webgpu/*.c")
    add_includedirs("src")
    add_includedirs("third_party/webgpu-headers/include", {public = true})
target_end()

-- the header-only C++23 API, which consumers build with C++23
target("gir_cpp")
    set_kind("headeronly")
    add_deps("gir", "gir_vulkan", {public = true})
    add_includedirs("bindings/cpp/include", {public = true})
    add_headerfiles("bindings/cpp/include/(gir/*.hpp)")
target_end()

-- the same headers over the WebGPU driver, for gir/webgpu.hpp in place of gir/vulkan.hpp
target("gir_cpp_webgpu")
    set_kind("headeronly")
    add_deps("gir", "gir_webgpu", {public = true})
    add_includedirs("bindings/cpp/include", {public = true})
    add_headerfiles("bindings/cpp/include/(gir/*.hpp)")
target_end()

-- the C++ API's GPU tests, which need the Vulkan SDK: xmake build test_cpp, then xmake run test_cpp
target("test_cpp")
    set_kind("binary")
    set_default(false)
    set_languages("gnu11", "c++23")
    add_deps("gir_cpp")
    add_files("bindings/cpp/tests/test_cpp.cpp", "bindings/cpp/tests/test_cpp_api.cpp")
    -- the rule writes the SPIR-V to its default directory, which the define below names
    add_rules("utils.glsl2spv", {targetenv = "vulkan1.1"})
    add_files("tests/shaders/add.comp", "tests/shaders/tri.vert", "tests/shaders/color.frag")
    if is_plat("windows", "mingw") then
        add_links("vulkan-1")
    else
        add_links("vulkan")
        add_syslinks("pthread")
    end
    on_load(function (target)
        local sdk = os.getenv("VULKAN_SDK")
        if sdk then
            target:add("linkdirs", path.join(sdk, is_plat("windows", "mingw") and "Lib" or "lib"))
        end
        local shaders = path.absolute(path.join(target:autogendir(), "rules", "utils", "glsl2spv")):gsub("\\", "/")
        target:add("defines", "GIR_TEST_SHADER_DIR=\"" .. shaders .. "\"")
    end)
target_end()
