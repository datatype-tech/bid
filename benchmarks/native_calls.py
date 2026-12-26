"""Compare direct calls from Bid and C to the same separately compiled C library."""

import csv
import os
from pathlib import Path
import re
import resource
import statistics
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
BID = BUILD / "release" / "bid"
CALLS = 50_000_000
ROUNDS = 7
EXPECTED = str((42 + CALLS * 17) % 1_000_003)

LIBRARY = """#include <stdint.h>

int32_t nc_step(int32_t value, int32_t increment) {
    int32_t sum = value + increment;
    return sum >= 1000003 ? sum - 1000003 : sum;
}
"""
C_MAIN = f"""#include <stdint.h>
#include <stdio.h>

int32_t nc_step(int32_t value, int32_t increment);

int main(void) {{
    int32_t x = 42;
    for (int32_t i = 0; i < {CALLS}; i++) x = nc_step(x, 17);
    printf("%d", x);
    return 0;
}}
"""
BID_MAIN = f"""var native = import("std.native");
var step(value, increment) => native.call("nc_step", "i32(i32,i32)", value, increment);

var main() => {{
    var x = 42;
    for (var i = 0; i < {CALLS}; i++) x = step(x, 17);
    print(x);
}}
"""


def run(work, *args):
    return subprocess.check_output(args, cwd=work, text=True, timeout=30)


def build_c(work):
    (work / "step.c").write_text(LIBRARY)
    (work / "main.c").write_text(C_MAIN)
    cc = ["cc", "-std=c17", "-O3", "-fno-lto"]
    run(work, *cc, "-fPIC", "-c", "step.c", "-o", "step.o")
    run(work, "ar", "rcs", "libstep.a", "step.o")
    run(work, *cc, "-shared", "step.o", "-o", "libstep.so")
    libraries = {"static": work / "libstep.a", "shared": work / "libstep.so"}
    for kind, library in libraries.items():
        run(work, *cc, "main.c", library, "-o", f"C-{kind}")
    return libraries


def build_bid(work, libraries):
    (work / "main.bid").write_text(BID_MAIN)
    flags = ["--no-cache", "-q", "-O3", "--num32", "main.bid"]
    ir = run(work, BID, "ir", *flags)
    main = re.search(r"^define .* @main\([^}]+\n}", ir, re.MULTILINE)
    direct = main and re.search(r"\bcall\b[^\n]*@nc_step\(", main.group())
    if not direct or "dlsym" in ir or "bid_ffi_" in ir:
        raise RuntimeError(f"expected direct nc_step call in optimized LLVM IR\n{ir}")
    for kind, library in libraries.items():
        run(work, BID, "build", *flags, "--link", library, "-o", f"Bid-{kind}")


def sample(executable, env):
    before = resource.getrusage(resource.RUSAGE_CHILDREN).ru_utime
    start = time.perf_counter()
    out = subprocess.check_output([executable], text=True, env=env, timeout=15)
    wall = time.perf_counter() - start
    user = resource.getrusage(resource.RUSAGE_CHILDREN).ru_utime - before
    if out != EXPECTED:
        raise RuntimeError(f"{executable} returned {out!r}, expected {EXPECTED!r}")
    return user * 1000, wall * 1000


def measure(work, libraries, writer):
    env = dict(os.environ, LD_LIBRARY_PATH=str(work))
    cases = [(kind, lang) for kind in libraries for lang in ("C", "Bid")]
    timings = {key: [] for key in cases}
    for kind, lang in cases:
        # A static link defines the function, a shared link references it.
        symbols = run(work, "nm", f"{lang}-{kind}")
        binding = "T" if kind == "static" else "U"
        if not re.search(rf"\b{binding} nc_step$", symbols, re.MULTILINE):
            raise RuntimeError(f"{lang}-{kind} did not use the expected library")
    for index in range(ROUNDS + 1):
        order = reversed(cases) if index % 2 else cases
        for kind, lang in order:
            user, wall = sample(work / f"{lang}-{kind}", env)
            if index:
                timings[kind, lang].append(user)
                writer.writerow([kind, lang, index, CALLS, EXPECTED, user, wall])
    for kind in libraries:
        c = statistics.median(timings[kind, "C"])
        bid = statistics.median(timings[kind, "Bid"])
        print(f"{kind}: Bid {bid:.3f} ms, C {c:.3f} ms, Bid/C {bid / c:.3f}")


def main():
    for compiler in ("cc", BID):
        print(run(BUILD, compiler, "--version").splitlines()[0])
    with tempfile.TemporaryDirectory(dir=BUILD) as temp:
        work = Path(temp)
        libraries = build_c(work)
        build_bid(work, libraries)
        with (BUILD / "native_calls.csv").open("w", newline="") as output:
            writer = csv.writer(output)
            writer.writerow(["link", "language", "round", "calls", "value", "user_ms", "wall_ms"])
            measure(work, libraries, writer)


if __name__ == "__main__":
    main()
