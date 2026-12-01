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
        add_cxflags("/Zl", "/GS-", {force = true})
        add_cxxflags("/GR-", "/Zc:threadSafeInit-", {force = true})
        add_shflags("/NODEFAULTLIB", "/ENTRY:DllMain", "/INCREMENTAL:NO",
            "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT", {force = true})
    elseif is_plat("linux") then
        set_toolchains("clang")
        add_files("src/platform/linux/*.cpp")
        add_cxflags("-ffreestanding", "-fno-stack-protector", "-fvisibility=hidden",
            {force = true})
        add_cxxflags("-fno-rtti", "-fno-threadsafe-statics", {force = true})
        add_shflags("-fuse-ld=lld", "-nostdlib", "-Wl,--no-undefined",
            "-Wl,-z,relro,-z,now", {force = true})
    end

target("phoenix-loader")
    set_kind("binary")
    set_default(is_plat("windows"))

    if is_plat("windows") then
        set_toolchains("clang-cl")
        set_toolset("ld", "lld-link")
        add_files("src/loader/windows/*.cpp")
        add_includedirs("include")
        add_defines("WIN32_LEAN_AND_MEAN", "NOMINMAX", "UNICODE", "_UNICODE")
        add_defines("_WIN32_WINNT=0x0A00")
        add_syslinks("kernel32")
        add_cxflags("/Zl", "/GS-", {force = true})
        add_cxxflags("/GR-", "/Zc:threadSafeInit-", {force = true})
        add_ldflags("/NODEFAULTLIB", "/ENTRY:loader_entry", "/SUBSYSTEM:CONSOLE",
            "/INCREMENTAL:NO", "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT",
            {force = true})
    else
        set_enabled(false)
    end
