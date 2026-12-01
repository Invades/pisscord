set_xmakever("3.0.0")
set_project("pisscord")
set_version("0.1.0")

set_allowedplats("windows", "linux")
set_allowedarchs("windows|x64", "linux|x86_64")
set_allowedmodes("debug", "release")
set_defaultmode("debug")

set_languages("c++20")
set_exceptions("no-cxx")
set_warnings("allextra", "error")
add_rules("mode.debug", "mode.release")

includes("packages/dobby.lua")
add_requires("dobby 2026.12.06", {system = false, configs = {shared = false}})

target("phoenix")
    set_kind("shared")
    add_files("src/*.cpp")
    add_files("src/hooks/*.cpp")
    add_packages("dobby")
    add_headerfiles("include/(phoenix/*.h)")
    add_includedirs("include", {public = true})
    add_includedirs("src")
    add_defines("PHOENIX_BUILD")

    if is_plat("windows") then
        set_toolchains("clang-cl")
        set_toolset("sh", "lld-link")
        add_files("src/platform/windows/*.cpp")
        add_defines("WIN32_LEAN_AND_MEAN", "NOMINMAX", "UNICODE", "_UNICODE")
        add_defines("_WIN32_WINNT=0x0A00")
        add_syslinks("kernel32")
        add_shflags("/INCREMENTAL:NO", "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
            {force = true})
    elseif is_plat("linux") then
        set_toolchains("clang")
        add_files("src/platform/linux/*.cpp")
        add_files("src/runtime/syscalls.cpp")
        add_syslinks("dl", "pthread")
    end
target("phoenix-loader")
    set_kind("binary")
    add_includedirs("include")
    add_deps("phoenix", {inherit = false})

    if is_plat("windows") then
        set_toolchains("clang-cl")
        set_toolset("ld", "lld-link")
        add_files("src/loader/windows/*.cpp")
        add_defines("WIN32_LEAN_AND_MEAN", "NOMINMAX", "UNICODE", "_UNICODE")
        add_defines("_WIN32_WINNT=0x0A00")
        add_syslinks("kernel32")
        add_ldflags("/SUBSYSTEM:CONSOLE", "/INCREMENTAL:NO", "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
            {force = true})
    elseif is_plat("linux") then
        set_toolchains("clang")
        add_files("src/loader/linux/*.cpp", "src/runtime/syscalls.cpp")
        add_includedirs("src")
        add_syslinks("dl", "pthread")
    end
