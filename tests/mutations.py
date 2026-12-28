#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks that the tests can fail.

Puts one realistic bug at a time into a copy of the sources and runs the tests on it.
Every bug must be detected. Set CXX to choose the compiler.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Description, file, code to replace (must occur once), replacement
MUTATIONS = [
    ("search skips the end of a block", "text.cpp", "for (; i + block <= positions; i += block)",
     "for (; i + block <= positions; i += block + 1)"),
    ("large numbers lose precision", "text.cpp", "(std::uint64_t{1} << 53)", "(std::uint64_t{1} << 63)"),
    ("time zones applied backwards", "text.cpp", "minute - zone_minutes", "minute + zone_minutes"),
    ("or binds like and", "filter.cpp", "std::move(node), both(depth))", "std::move(node), single(depth))"),
    ("required text taken from or", "filter.cpp", "if (node.kind == Kind::both) {",
     "if (node.kind == Kind::both || node.kind == Kind::either) {"),
    ("short records keep old values", "table.cpp",
     "fields_[slot_of_column_[next]] = {};", "{}"),
    ("doubled quotes end a field", "table.cpp", "quoted && i + 1 < field.size()", "false && i + 1 < field.size()"),
    ("escaped quote ends a string", "table.cpp", "                escaped = true;\n                ++at;",
     "                escaped = true;"),
    ("parts ignore open quotes", "scan.hpp", "part.starts_quoted = quoted;", "part.starts_quoted = false;"),
    ("parts start in mid-record", "scan.hpp", "(all[at - 1] != '\\n' || part.starts_quoted)",
     "part.starts_quoted"),
    ("quotes after a part are missed", "scan.hpp",
     "all.substr(part.end, last - part.end).find('\"') ==\n                                  std::string_view::npos",
     "true"),
    ("escapes hide required text", "scan.hpp", "region.substr(at).find('\\\\') == std::string_view::npos", "true"),
    ("percentile buckets merge wrongly", "summary.hpp", "add(other.first + int(i),", "add(first + int(i),"),
    ("limit ignores earlier parts", "cli.cpp", "left -= std::min<std::uint64_t>(left, lines.ends.size());", ""),
]


FLAGS = ["-std=c++20", "-O1", "-pthread"]
CXX = os.environ.get("CXX", "c++")


def compile_object(source, target):
    subprocess.run([CXX, *FLAGS, "-c", str(source), "-o", str(target)], check=True)


def run_tests(objects, program, timeout):
    subprocess.run([CXX, "-pthread", *map(str, objects), "-o", str(program)], check=True)
    return subprocess.run([str(program)], capture_output=True, timeout=timeout).returncode


def outcome(number, work, objects, timeout):
    """Compiles only what the change affects; the other objects are reused."""
    _, name, old, new = MUTATIONS[number]
    folder = work / str(number)
    for part in ("src", "tests"):
        shutil.copytree(ROOT / part, folder / part)
    path = folder / "src" / name
    source = path.read_text()
    if source.count(old) != 1:
        return "OUT OF DATE: the code to change was not found once"
    path.write_text(source.replace(old, new))
    affected = [name] if name.endswith(".cpp") else ["cli.cpp", "tests.cpp"]
    linked = dict(objects)
    for file in affected:
        linked[file] = folder / (file + ".o")
        compile_object(folder / ("tests" if file == "tests.cpp" else "src") / file, linked[file])
    linked = linked.values()
    try:
        code = run_tests(linked, folder / "program", timeout)
    except subprocess.TimeoutExpired:
        return "detected (hang)"
    if code < 0:
        return "detected (crash)"
    return "detected (failed check)" if code else "MISSED"


def main():
    with tempfile.TemporaryDirectory() as folder, ThreadPoolExecutor(4) as pool:
        work = pathlib.Path(folder)
        sources = [p for p in (ROOT / "src").glob("*.cpp") if p.name != "main.cpp"]
        sources.append(ROOT / "tests/tests.cpp")
        objects = {p.name: work / (p.stem + ".o") for p in sources}
        list(pool.map(lambda p: compile_object(p, objects[p.name]), sources))
        start = time.monotonic()
        if run_tests(objects.values(), work / "unchanged", 300) != 0:
            print("The tests fail without any change. Fix that first.")
            return 1
        timeout = 15 + 5 * (time.monotonic() - start)
        results = list(pool.map(lambda i: outcome(i, work, objects, timeout),
                                range(len(MUTATIONS))))
    for mutation, result in zip(MUTATIONS, results):
        print(f"{mutation[0]:38} {result}")
    return 0 if all(r.startswith("detected") for r in results) else 1


if __name__ == "__main__":
    sys.exit(main())
