"""Run from the repository root after building build/release on Linux."""
import csv
import os
from pathlib import Path
import statistics
import subprocess
import tempfile
import time

root = Path.cwd()
build = root / "build/release"
bid = build / "bid"
samples = 5
results = root / "build/stress.csv"


def run(args, expected=None, marker=None):
    start = time.perf_counter()
    proc = subprocess.run(["/usr/bin/time", "-o", "rss", "-f", "%M", *args],
                          cwd=work, env=env, capture_output=True, text=True, timeout=60)
    ms = (time.perf_counter() - start) * 1000
    if (proc.returncode or (expected is not None and proc.stdout.strip() != str(expected))
            or (marker and marker not in proc.stderr)):
        raise RuntimeError((args, proc.returncode, proc.stdout[:200], proc.stderr[:500]))
    return ms, int((work / "rss").read_text())


def measure(name, n, args, expected=None, marker=None):
    run(args, expected, marker)
    times, memory = [], []
    for i in range(samples):
        ms, rss = run(args, expected, marker)
        writer.writerow([name, n, i + 1, round(ms, 3), rss])
        times.append(ms)
        memory.append(rss)
    output.flush()
    print(f"{name:16} {n:10}  {statistics.median(times):9.2f} ms "
          f"[{min(times):.2f}, {max(times):.2f}]  {max(memory)/1024:.2f} MiB", flush=True)


def native(name, n, source, expected, *flags):
    (work / "main.bid").write_text(source)
    run([bid, "build", "--no-cache", "-O3", *flags, "main.bid", "-o", "app"])
    measure(name, n, ["./app"], expected)


def reference(n):
    # Find the period to check even long runs independently of the Bid executable.
    x, seen, values = 42, {}, []
    while x not in seen:
        seen[x] = len(values)
        values.append(x)
        x = (x * 997 + 123) % 1000003
    return values[n] if n < len(values) else values[seen[x] + (n - seen[x]) % (len(values) - seen[x])]


with tempfile.TemporaryDirectory(dir=build) as tmp, results.open("w") as output:
    work = Path(tmp)
    env = dict(os.environ, BID_CACHE_DIR=str(work / "cache"))
    writer = csv.writer(output)
    writer.writerow(["case", "size", "sample", "wall_ms", "peak_kib"])
    print(subprocess.check_output([bid, "--version"], text=True).strip())
    for n in (100, 1000, 4000):
        functions = "".join(f"var f{i}(x) => x + {i};\n" for i in range(n))
        calls = "".join(f"    x = f{i}(x);\n" for i in range(n))
        (work / "main.bid").write_text(functions + "var main() => {\n    var x = 0;\n" +
                                       calls + "    print(x);\n}\n")
        measure("check", n, [bid, "check", "--no-cache", "main.bid"])
        if n <= 1000:
            expected = n * (n - 1) // 2
            measure("jit_uncached", n, [bid, "run", "--no-cache", "-O2", "main.bid"], expected)
            cached = [bid, "run", "--cache-info", "-O2", "main.bid"]
            run(cached, expected, "cache miss")
            measure("jit_cached", n, cached, expected, "cache hit")
    n = 100000000
    expected = reference(n)
    for width in ("32", "64"):
        native("integer_" + width, n, f"""var main() => {{
    var x = 42;
    for (!{n}) x = (x * 997 + 123) % 1000003;
    print(x);
}}""", expected, "--num" + width)
    for n in (10000, 100000, 1000000):
        for reuse in (True, False):
            create = "var xs = std.collections.numbers();"
            native("list_reuse" if reuse else "list_churn", n, f"""var std = import("std");
var main() => {{
    var total = 0;
    {create if reuse else ""}
    for (!{n}) {{
        {"xs.clear();" if reuse else create}
        xs.push(1);
        total += xs.get(0);
    }}
    print(total);
}}""", n)
    run(["cc", "-std=c17", "-O3", "-Wall", "-Wextra", "-Werror", "-I", root / "runtime",
         root / "benchmarks/async_queue.c", build / "libbidrt.a", "-Wl,--wrap=poll,--wrap=__poll_chk",
         "-pthread", "-lm", "-ldl", "-o", "queue"])
    for n in (512, 1024, 2048, 4096, 8192):
        measure("pending_reads", n, ["./queue", str(n)], n)
