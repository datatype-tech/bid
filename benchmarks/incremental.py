"""Measure cold, unchanged and single-module edits, checking each native output."""
import csv
import os
from pathlib import Path
import statistics
import subprocess
import tempfile
import time

build = Path("build/release").resolve()
bid = build / "bid"
modules = 8
functions = 125
rounds = 5


def module_body(value):
    declarations = "".join(f"var f{i}(x) => x + {i};\n" for i in range(functions))
    calls = "".join(f"    x = f{i}(x);\n" for i in range(functions))
    return declarations + "var apply(x) => {\n" + calls + f"    return x + {value};\n}}\n"


def measure(command, phase, marker, value):
    split = command == "incremental"
    args = [bid, "build" if split else command, "--cache-info", "-q"]
    if split:
        args.append("--incremental")
    if command != "check":
        args += ["-O2", "-o", "app" if command != "obj" else "app.o"]
    start = time.perf_counter()
    result = subprocess.run(args, env=env, cwd=work, text=True, capture_output=True, timeout=60)
    ms = (time.perf_counter() - start) * 1000
    if result.returncode or marker not in result.stderr:
        raise RuntimeError((args, result.stderr))
    hits = result.stderr.count("module object hit" if split else "module IR hit")
    if phase == "edit" and hits != modules - 1:
        raise RuntimeError(result.stderr)
    if command != "check" and command != "obj":
        actual = subprocess.check_output([work / "app"], text=True, timeout=5)
        if actual != str(sum(range(functions)) * modules + value):
            raise RuntimeError(actual)
    key = command + "_" + phase
    results.setdefault(key, []).append(ms)
    writer.writerow([key, index, round(ms, 3), hits])


results = {}
with tempfile.TemporaryDirectory(dir=build) as tmp, open("build/incremental.csv", "w") as output:
    work = Path(tmp)
    writer = csv.writer(output)
    writer.writerow(["phase", "round", "wall_ms", "module_hits"])
    imports = "".join(f'var m{i}=import("m{i}");\n' for i in range(modules))
    calls = "".join(f"x=m{i}.apply(x);\n" for i in range(modules))
    (work / "main.bid").write_text(imports + "var main()=>{var x=0;\n" + calls + "print(x);}")
    for i in range(modules):
        (work / f"m{i}.bid").write_text(module_body(0))
    for index in range(rounds):
        env = os.environ.copy()
        for command in ("check", "build"):
            env["BID_CACHE_DIR"] = str(work / f"cache-{command}-{index}")
            (work / "m0.bid").write_text(module_body(0))
            layer = "object" if command == "build" else "check"
            measure(command, "cold", layer + " cache miss", 0)
            measure(command, "warm", layer + " cache hit", 0)
        measure("obj", "warm", "object cache hit", 0)
        (work / "m0.bid").write_text(module_body(1))
        measure("build", "edit", "object cache miss", 1)
        measure("build", "after_edit", "object cache hit", 1)
        env["BID_CACHE_DIR"] = str(work / f"split-{index}")
        (work / "m0.bid").write_text(module_body(0))
        measure("incremental", "cold", "module object miss", 0)
        measure("incremental", "warm", "module object hit", 0)
        (work / "m0.bid").write_text(module_body(1))
        measure("incremental", "edit", "module object miss", 1)
for name, samples in results.items():
    print(f"{name:20} {statistics.median(samples):8.2f} ms")
