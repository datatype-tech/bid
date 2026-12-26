"""Compile matched native kernels. Run from repo root on Linux."""
import csv
import math
from pathlib import Path
import resource
import shutil
import statistics
import subprocess
import tempfile
import time

build = Path("build/release").resolve()
bid = build / "bid"
compilers = {"Bid": bid, "C": "gcc"}
if shutil.which("rustc"):
    compilers["Rust"] = "rustc"
else:
    print("rustc unavailable, skipping Rust")
for compiler in compilers.values():
    print(subprocess.check_output([compiler, "--version"], text=True).splitlines()[0])


def sources(case):
    if case in ("i32", "i64", "f64"):
        fp = case == "f64"
        start = "0.125" if fp else "42"
        op = "x * 0.99999999 + 0.00000002" if fp else "(x * 997 + 123) % 1000003"
        ctype = {"i32": "int32_t", "i64": "int64_t", "f64": "double"}[case]
        bid_body = f"var x = {start}; for (!50000000) x = {op};"
        c_body = f"{ctype} x = {start}; for (int i=0; i<50000000; ++i) x = {op};"
        rust_body = f"let mut x: {case} = {start}; for _ in 0..50000000 {{ x = {op}; }}"
    elif case == "gcd":
        bid_body = """var x = 0;
        for (var i = 1; i <= 3000000; i++) {
            var a = i; var b = 1000003;
            while (b != 0) { var r = a % b; a = b; b = r; }
            x += a;
        }"""
        c_body = """int32_t x = 0;
        for (int i=1; i<=3000000; ++i) {
            int a=i, b=1000003;
            while (b) { int r=a%b; a=b; b=r; }
            x += a;
        }"""
        rust_body = """let mut x: i32 = 0;
        for i in 1..=3000000 {
            let (mut a, mut b) = (i, 1000003);
            while b != 0 { let r = a % b; a = b; b = r; }
            x += a;
        }"""
    else:
        zeros = ",".join(["0"] * 256)
        bid_body = f"""var a = [{zeros}];
        for (var i = 0; i < 50000000; i++) a[i % 256] += i % 7;
        var x = 0;
        for (var v in a) x += v;"""
        c_body = """int a[256] = {0};
        for (int i=0; i<50000000; ++i) a[i % 256] += i % 7;
        int x=0;
        for (int j=0; j<256; ++j) x += a[j];"""
        rust_body = """let mut a = [0i32; 256];
        for i in 0..50000000 { a[i % 256] += (i % 7) as i32; }
        let x: i32 = a.iter().sum();"""
    return {
        "Bid": f'var main() => {{ {bid_body} print(x); }}',
        "C": '#include <stdint.h>\n#include <stdio.h>\nint main(void) { ' +
             c_body + ' printf("%.15g", (double)x); }',
        "Rust": 'fn main() { ' + rust_body + ' println!("{}", x); }'
    }


def sample(path):
    before = resource.getrusage(resource.RUSAGE_CHILDREN).ru_utime
    start = time.perf_counter()
    out = subprocess.check_output([path], timeout=20, text=True)
    wall = time.perf_counter() - start
    user = resource.getrusage(resource.RUSAGE_CHILDREN).ru_utime - before
    return float(out), user * 1000, wall * 1000


with tempfile.TemporaryDirectory(dir=build) as tmp, open("build/compare.csv", "w") as output:
    writer = csv.writer(output)
    writer.writerow(["case", "language", "round", "value", "user_ms", "wall_ms"])
    for case in ("i32", "i64", "f64", "gcd", "array"):
        commands = {
            "Bid": [bid, "build", "--no-cache", "-q", "-O3",
                    "--num64" if case == "i64" else "--num32", "main.bid"],
            "C": ["gcc", "-std=c17", "-O3", "-ffp-contract=off", "main.c"],
            "Rust": ["rustc", "-C", "opt-level=3", "main.rs"]
        }
        data = {lang: [] for lang in compilers}
        for lang, code in sources(case).items():
            (Path(tmp) / commands[lang][-1]).write_text(code)
            if lang in compilers:
                subprocess.run([*commands[lang], "-o", lang], cwd=tmp, check=True, timeout=30)
        expected = sample(Path(tmp) / "C")[0]
        for i in range(8):
            order = list(compilers)
            for lang in order[i % len(order):] + order[:i % len(order)]:
                result, user, wall = sample(Path(tmp) / lang)
                if not math.isclose(expected, result, rel_tol=1e-13 if case == "f64" else 0):
                    raise RuntimeError((case, lang, expected, result))
                if i:
                    data[lang].append(user)
                    writer.writerow([case, lang, i, result, user, wall])
        medians = {k: round(statistics.median(v), 3) for k, v in data.items()}
        print(case, expected, medians, "Bid/C time", round(medians["Bid"]/medians["C"], 3), flush=True)
