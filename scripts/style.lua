import("core.base.json")
import("lib.detect.find_tool")

function main(action)
    action = action or "check"
    assert(action == "check" or action == "format" or action == "lint",
        "usage: xmake lua scripts/style.lua [check|format|lint]")

    local root = path.absolute(path.join(os.scriptdir(), ".."))
    local required = io.readfile(path.join(root, ".llvm-version")):trim()
    local name = action == "lint" and "clang-tidy" or "clang-format"
    local tool = find_tool(name .. "-" .. required:match("^%d+")) or find_tool(name)
    assert(tool, "%s %s must be available on PATH", name, required)
    local version = os.iorunv(tool.program, {"--version"}):match("version%s+(%d+%.%d+%.%d+)")
    assert(version == required, "%s %s is required by .llvm-version; found %s",
        name, required, version or "an unknown version")

    local extensions = { [".c"] = true, [".cc"] = true, [".cpp"] = true, [".cxx"] = true }
    local sources = {}
    local arguments
    if action == "lint" then
        local database = path.join(root, "build", "compile_commands.json")
        assert(os.isfile(database),
            "Generate the compilation database: xmake project -k compile_commands build")
        local seen = {}
        for _, entry in ipairs(json.loadfile(database)) do
            local source = path.absolute(entry.file, entry.directory)
            -- Compilation databases may use a different drive/path case on Windows.
            local relative = is_host("windows") and path.relative(source:lower(), root:lower())
                or path.relative(source, root)
            relative = relative:gsub("\\", "/")
            if (relative:startswith("src/") or relative:startswith("tests/"))
                and extensions[path.extension(source)] and not seen[source] then
                table.insert(sources, source)
                seen[source] = true
            end
        end
        arguments = {"-p=" .. path.join(root, "build"),
            "--config-file=" .. path.join(root, ".clang-tidy")}
    else
        for _, extension in ipairs({".h", ".hh", ".hpp", ".hxx"}) do
            extensions[extension] = true
        end
        for _, directory in ipairs({"include", "src", "tests"}) do
            for _, source in ipairs(os.files(path.join(root, directory, "**"))) do
                if extensions[path.extension(source)] then
                    table.insert(sources, source)
                end
            end
        end
        arguments = {"--style=file:" .. path.join(root, ".clang-format"), "--Werror",
            action == "check" and "--dry-run" or "-i"}
    end

    assert(#sources > 0, "No project sources found for %s", action)
    table.sort(sources)
    os.execv(tool.program, table.join(arguments, sources))
    print("PASS: %s (%d files, %s %s)", action, #sources, name, required)
end
