# Bid

Bid is a statically typed programming language with a C17 frontend and an LLVM 18 backend. This guide describes version 0.5.0. For the complete language reference, see the [Chinese manual](docs/README.md).

## Build and run

On Ubuntu 24.04, install a C17 compiler, C++ toolchain, CMake 3.20 or later, and LLVM 18 development files.

```sh
sudo apt install build-essential cmake llvm-18-dev zlib1g-dev libzstd-dev
cmake -S . -B build -DLLVM_DIR="$(llvm-config-18 --cmakedir)"
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/bid run examples/hello.bid
```

The example prints `Hello, Bid!`. Tests marked skipped have not run. Local TCP tests require permission to create loopback sockets.

```sh
export PATH="$PWD/build:$PATH"
bid init build/hello
bid check build/hello
bid run build/hello
bid build -O2 build/hello -o build/hello-app
./build/hello-app
```

`bid init` creates a `main.bid` file and refuses to overwrite an existing one. `bid run` normally uses the LLVM JIT. `bid build` produces an executable. Pass arguments to a program after `--`, for example `bid run app.bid -- input.json`.

## Language overview

```bid
var factorial(n) => n <= 1 ? 1 : n * factorial(n - 1);

@tailrec
var sum(n, total) => {
    return total if n == 0;
    return sum(n - 1, total + n);
}

var main() => {
    const answer = factorial(5);
    for (i in 1..=3) print("{num} ", i);
    print("factorial = {num}, sum = {num}\n", answer, sum(10, 0));
}
```

This prints `1 2 3 factorial = 120, sum = 55`. Types are inferred from initializers and function calls. `const` prevents reassignment. Conditions require `bool`. The range `a..b` excludes `b` and `a..=b` includes it. Range endpoints are evaluated once. `return`, `break`, and `continue` support a trailing `if` condition.

Direct and mutual recursion are supported. A recursive function needs a base return from which its result type can be inferred. `@tailrec` checks direct self calls in return position and lowers them to a loop, including at `-O0`. Ordinary recursive calls use a stack. Runtime depth and stack-distance checks reduce the risk of stack exhaustion, but cannot guarantee safety for every stack size or native call.

The `num` type is a signed integer. The compiler chooses one width for the program, starting with 32 bits and widening to 64 bits when it can determine this is needed. Use `--num32` or `--num64` to select a width explicitly. Runtime arithmetic does not automatically widen. `double` is a floating-point type. See the [numeric rules](docs/08-syntax.md).

Functions can be passed as values. Closures capture values by default, with explicit reference capture available through syntax such as `[&n]() => n++`. Bid also supports objects, inheritance, interfaces, modules and local packages. See the [functions and objects reference](docs/04-functions-objects.md) and [modules reference](docs/05-modules.md).

## Memory and errors

Bid has no runtime garbage collector or explicit ownership annotations. The compiler reuses and releases some local collections and iteration snapshots when it can establish that they do not escape. Other dynamic allocations can remain until the thread ends. Files, sockets and native library handles must be closed according to their APIs.

The compiler rejects statically detectable errors. Some operations, including dynamic array indexing and integer division, have runtime checks. Standard library operations can report recoverable errors. Save the result with `std.result(expression)` and inspect `.ok`, `.value`, and `.error`. Native libraries execute in the same process and must be called with correct signatures and resource conventions.

## Standard library and native libraries

Import standard modules using `import("std")` or a module such as `import("std.collections")`. The library includes collections, strings, JSON, math, tests, files, processes, threads, atomic integers, and TCP networking. Asynchronous TCP operations use Futures with `poll()`, `.await`, and `cancel()`. General asynchronous functions and a background executor are not implemented.

The [standard library signature reference](docs/api.md) lists available overloads. The [concurrency guide](docs/concurrency.md) describes the supported thread and network constraints.

Bid can link native C ABI functions using `std.native`, generate C or C++ adapters with `bid-bind`, and load supported Linux shared libraries at runtime with `std.ffi`. For example, from the repository root:

```sh
bid run examples/native --link examples/native/add.c
```

This prints `42`. See [native linking](docs/native.md), [binding generation](docs/native-bind.md), and [dynamic loading](docs/ffi.md) for supported signatures and platform limits.

## Compiler options and platform limits

`bid check` checks a program without executing it. `bid deps` lists source dependencies. `bid ir`, `bid bc`, and `bid obj` emit LLVM IR, bitcode, and an object file. Optimization levels include `-O0`, `-O1`, `-O2`, `-O3`, `-Os`, and `-Oz`.

The compiler caches results for supported Linux file-based builds. Use `--cache-info` to inspect reuse and `--no-cache` to disable it. `--incremental` enables optional module-level incremental builds. See the [toolchain guide](docs/10-toolchain.md) and [command-line reference](docs/cli.md).

From Linux, target Linux x64 or ARM64, Windows x64, macOS ARM64 or x64, and WebAssembly. Use `--shared` to publish top-level `export` functions as a shared library or a standalone Wasm module.

```sh
./build/bid build --shared --num32 -O2 examples/shared/math.bid -o build/math.so
./build/bid run examples/shared/main.bid --link build/math.so
./build/bid build --target wasm --shared --num32 examples/shared/math.bid -o build/math.wasm
```

The Linux example prints `42 120`. Linux supports the full Bid runtime. Other targets currently require code that links without the Bid POSIX runtime. See [targets and shared libraries](docs/targets.en.md) for toolchains, ABI rules, Windows and macOS examples, and WASI and JavaScript usage. Performance results and measurement conditions are recorded in [benchmarks](benchmarks/README.md).

## License

Bid source code and accompanying documentation are available under the [MIT License](LICENSE).
