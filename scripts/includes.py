"""Check project includes using IWYU and the active compilation database."""

import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys


def main():
    root = Path(__file__).resolve().parent.parent
    database = root / "build" / "compile_commands.json"
    if not database.is_file():
        sys.exit("Generate the compilation database: xmake project -k compile_commands build")

    binary = shutil.which("include-what-you-use")
    if not binary:
        sys.exit("include-what-you-use must be available on PATH")
    binary = Path(binary).resolve()
    version = subprocess.check_output([binary, "--version"], text=True)
    match = re.search(r"clang version (\d+)\.", version)
    if not match:
        sys.exit(f"Cannot determine IWYU's Clang version: {version.strip()}")
    major = match.group(1)

    compiler = shutil.which(f"clang-{major}") or shutil.which("clang")
    if not compiler:
        sys.exit(f"Clang {major} must be available on PATH for the installed IWYU")
    compiler_version = subprocess.check_output([compiler, "--version"], text=True)
    if not re.search(rf"clang version {major}\.", compiler_version):
        sys.exit(f"IWYU needs Clang {major} resource headers; found {compiler_version.splitlines()[0]}")
    resource = subprocess.check_output([compiler, "-print-resource-dir"], text=True).strip()
    # Prebuilt IWYU packages may retain their build machine's resource path.
    arguments = [f"-resource-dir={resource}", "-Xiwyu", "--error=1"]

    if sys.platform == "win32":
        search = subprocess.run(
            [compiler, "-E", "-v", "-x", "c++", os.devnull],
            check=True, capture_output=True, text=True,
        ).stderr
        sdk = next((Path(line.strip()).parent for line in search.splitlines()
                    if Path(line.strip()).name.lower() == "um"
                    and (Path(line.strip()) / "Windows.h").is_file()), None)
        if sdk is None:
            sys.exit("Clang could not locate the Windows SDK; install the Visual Studio C++ workload")
        generator = binary.parent.parent / "share/include-what-you-use/mapgen/iwyu-mapgen-windowsh.py"
        if not generator.is_file():
            sys.exit(f"Install IWYU's upstream iwyu-mapgen-windowsh.py at {generator}; see README.md")
        mapping = root / "build" / ".iwyu" / "windows-sdk.imp"
        mapping.parent.mkdir(parents=True, exist_ok=True)
        with mapping.open("w", encoding="utf-8") as output:
            subprocess.run([sys.executable, generator, sdk], stdout=output, check=True)
        arguments += ["-Xiwyu", f"--mapping_file={mapping}",
                      "-Xiwyu", f"--mapping_file={root / 'scripts/iwyu.imp'}"]

    sources = set()
    for entry in json.loads(database.read_text()):
        source = (Path(entry["directory"]) / entry["file"]).resolve()
        if source.is_relative_to(root / "src") and source.suffix in {".c", ".cc", ".cpp", ".cxx"}:
            sources.add(source)
    if not sources:
        sys.exit("No project sources found in the compilation database")
    driver = binary.parent / "iwyu_tool.py"
    if not driver.is_file():
        sys.exit(f"IWYU's iwyu_tool.py must be installed beside {binary}")
    environment = dict(os.environ, IWYU_BINARY=str(binary))
    result = subprocess.run([sys.executable, driver, "-p", database.parent, *sorted(sources), "--", *arguments],
                            env=environment, cwd=root)
    if result.returncode:
        sys.exit(result.returncode)
    print(f"PASS: includes ({len(sources)} files)")


if __name__ == "__main__":
    main()
