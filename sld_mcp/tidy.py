"""clang-tidy (sld_mcp/.clang-tidy) in parallel, for the vcxproj's SldMcpClangTidy target.

Usage: tidy.py <clang-tidy.exe> <IntDir>

Lints every .cpp of the project. Findings print as MSBuild errors, so they fail the build.
"""
import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PROJECT_DIR = Path(__file__).resolve().parent
# clang's file:line:col: error: -> MSBuild's file(line,col): error: (Error List, clickable)
DIAGNOSTIC = re.compile(r"^(.+?):(\d+):(\d+): (error|warning):", re.MULTILINE)


def main():
    tidy, int_dir = Path(sys.argv[1]), Path(sys.argv[2]).resolve()
    if not tidy.exists():
        sys.exit(f"tidy.py: error: {tidy} not found -- install the VS component "
                 "'C++ Clang Compiler for Windows'.")
    commands = (int_dir / "tidy_command.txt").read_text().splitlines()
    if len(commands) != 1:
        sys.exit(f"tidy.py: error: expected one compile command for the .cpp files, got {len(commands)} "
                 "(a file with its own compile options?)")
    # clang rejects MSBuild's /c (compile only) as unused. /WX would make clang's warnings in
    # the vcpkg headers errors, which HeaderFilterRegex can't hide; .clang-tidy's
    # WarningsAsErrors decides what fails.
    command = f" {commands[0]} ".replace(" /c ", " ").replace(" /WX ", " ").strip()
    if " /c " in f" {command} " or " /WX " in f" {command} ":
        sys.exit(f"tidy.py: error: couldn't strip /c and /WX from the compile command: {command}")
    files = [line for line in (int_dir / "tidy_files.txt").read_text().splitlines() if line]
    database = int_dir / "tidy"
    database.mkdir(exist_ok=True)
    (database / "compile_commands.json").write_text(json.dumps(
        [{"directory": str(PROJECT_DIR), "command": f'cl.exe {command} "{f}"', "file": f} for f in files]))
    print("clang-tidy:", " ".join(Path(f).stem for f in files), flush=True)

    def run(file):
        return subprocess.run([str(tidy), "-p", str(database), "--quiet", file],
                              capture_output=True, text=True, encoding="utf-8", errors="replace")

    failed = False
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for result in pool.map(run, files):
            output = DIAGNOSTIC.sub(r"\1(\2,\3): \4:", result.stdout)
            # stderr: "N warnings generated." and the like, unless clang-tidy itself failed.
            if result.returncode != 0:
                output += result.stderr
            if output.strip():
                print(output, end="", flush=True)
            failed |= result.returncode != 0
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
