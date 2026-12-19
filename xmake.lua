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
