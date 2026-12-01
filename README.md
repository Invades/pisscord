# Pisscord

A Discord native client mod (codename: Discord Phoenix), for **Windows x64** and **Linux x86_64**.

**Massive WIP.**

## Features
Currently patches the simple local user check

## Build

Install [xmake 3.0 or newer](https://xmake.io/guide/quick-start.html) and
[LLVM 23.1.6](https://github.com/llvm/llvm-project/releases/tag/llvmorg-23.1.6).
On Windows, also install Visual Studio Build Tools with the C++ workload and a Windows 10/11
SDK.

## Checks

Generate the compilation database, then run clang-tidy:

```sh
xmake project -k compile_commands build
xmake lua scripts/style.lua lint
```

IWYU is an optional include audit, run separately with
`xmake lua scripts/style.lua includes`. It requires IWYU and its `iwyu_tool.py`
driver on PATH, plus IWYU's Windows SDK mapping generator on Windows.
Normal linting does not require IWYU.
