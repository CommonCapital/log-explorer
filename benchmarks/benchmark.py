#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Times common questions on an artificial log, next to grep and awk.

Usage: benchmark.py BUILD_FOLDER [MEGABYTES]   Needs that much free disk space.
The file is read once before measuring, so the times are for a file in memory.
"""
import pathlib
import subprocess
import sys
import tempfile
import time

build = pathlib.Path(sys.argv[1]).resolve()
size = sys.argv[2] if len(sys.argv) > 2 else "500"
logx = str(build / "logx")


def seconds(command, repeat=5):
    times = []
    for _ in range(repeat):
        start = time.perf_counter()
        output = subprocess.run(command, capture_output=True, text=True, check=True).stdout
        times.append(time.perf_counter() - start)
    return sorted(times)[repeat // 2], output


with tempfile.TemporaryDirectory() as folder:
    for kind in ("csv", "json"):
        path = f"{folder}/log.{kind}"
        with open(path, "wb") as file:
            subprocess.run([str(build / "logx_generate"), size, kind], stdout=file, check=True)
        _, records = seconds([logx, path, "--count"], 1)
        print(f"\n{size} MB {kind}, {int(records):,} records")
        for name, args in [
            ("text search, rare", ["-w", "user = u01234", "-c"]),
            ("text search, common", ["-w", "path contains /api", "-c"]),
            ("number condition", ["-w", "status >= 500", "-c"]),
            ("groups", ["-b", "path"]),
            ("groups with percentiles", ["-b", "path", "-s", "ms"]),
            ("plot over time", ["-p", "time"]),
        ]:
            print(f"  {name:26}{seconds([logx, path, *args])[0] * 1000:8.0f} ms", flush=True)
        one = seconds([logx, path, "-b", "path", "--threads", "1"], 3)[0]
        print(f"  {'groups, one thread':26}{one * 1000:8.0f} ms")
        if kind == "csv":
            ours = seconds([logx, path, "-w", "status >= 500", "-c"], 1)[1]
            t, theirs = seconds(["awk", "-F,", "$4 >= 500 {n++} END {print n}", path], 1)
            # awk compares the header's "status" as text, which counts it too.
            assert int(theirs) in (int(ours), int(ours) + 1), (ours, theirs)
            print(f"  {'awk, number condition':26}{t * 1000:8.0f} ms")
            ours = seconds([logx, path, "-w", "user = u01234", "-c"], 1)[1]
            t, theirs = seconds(["grep", "-c", "u01234", path], 1)
            assert ours == theirs, (ours, theirs)
            print(f"  {'grep, rare':26}{t * 1000:8.0f} ms")
        pathlib.Path(path).unlink()
