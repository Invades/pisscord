import("core.base.json")
import("lib.detect.find_tool")

function main(action)
    action = action or "check"
    assert(action == "check" or action == "format" or action == "lint" or action == "includes",
        "usage: xmake lua scripts/style.lua [check|format|lint|includes]")

    local root = path.absolute(path.join(os.scriptdir(), ".."))
    if action == "includes" then
        os.execv(is_host("windows") and "python" or "python3", {path.join(root, "scripts", "includes.py")})
        return
    end
    local name = action == "lint" and "clang-tidy" or "clang-format"
    local tool = find_tool(name)
    assert(tool, "%s must be available on PATH", name)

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
            if relative:startswith("src/")
                and extensions[path.extension(source)] and not seen[source] then
                table.insert(sources, source)
                seen[source] = true
            end
        end
        arguments = {"-p=" .. path.join(root, "build")}
    else
        for _, extension in ipairs({".h", ".hh", ".hpp", ".hxx"}) do
            extensions[extension] = true
        end
        for _, directory in ipairs({"include", "src"}) do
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
    print("PASS: %s (%d files, %s)", action, #sources, name)
end
