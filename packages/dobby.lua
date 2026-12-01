package("dobby")
    set_homepage("https://github.com/LavaGang/Dobby")
    set_description("LavaGang's cross-platform inline hook engine")
    set_license("Apache-2.0")
    set_urls("https://github.com/LavaGang/Dobby.git")
    add_versions("2026.12.06", "d7947c1725216891d93c09a4cf748f1f901bae0b")

    on_install("windows", "linux", function (package)
        local configs = {
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
            "-DCMAKE_SYSTEM_PROCESSOR=x86_64",
            "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
            "-DDOBBY_GENERATE_SHARED=OFF",
            "-DDOBBY_DEBUG=OFF",
            "-DDynamicBinaryInstrument=OFF",
            "-DPlugin.SymbolResolver=OFF",
            "-DPlugin.GlobalOffsetTableHook=OFF",
            "-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF"
        }
        if package:is_plat("linux") then
            table.insert(configs, "-DCMAKE_SYSTEM_NAME=Linux")
            table.insert(configs, "-DCMAKE_C_COMPILER=gcc")
            table.insert(configs, "-DCMAKE_CXX_COMPILER=g++")
        else
            table.insert(configs, "-DCMAKE_SYSTEM_NAME=Windows")
        end
        import("package.tools.cmake").install(package, configs)
        os.cp("include/dobby.h", package:installdir("include"))
    end)
package_end()
