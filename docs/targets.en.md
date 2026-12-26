# Targets and shared libraries

[中文](targets.md) · [Build instructions](../README.en.md) · [Example sources](../examples/shared)

Run the compiler on Linux. Choose the output platform with `--target`. The commands below use the repository root as the working directory and assume LLVM 18 includes the requested X86, AArch64 or WebAssembly backend.

| Target | Program | `--shared` | Linker |
| --- | --- | --- | --- |
| `native`, `linux` or omitted | Host ELF | `.so` | `cc` or `c++` |
| `linux-x64`, `linux-arm64` | ELF | `.so` | Host or matching GNU cross toolchain |
| `windows-x64`, `windows` | PE32+ `.exe` | `.dll` | MinGW-w64 or LLVM dlltool and GNU ld with i386pep |
| `macos-arm64`, `macos`, `mac` | Apple Silicon Mach-O | `.dylib` | `ld64.lld` |
| `macos-x64` | Intel Mach-O | `.dylib` | `ld64.lld` |
| `wasm32-wasi`, `wasm32`, `wasm` | WASI command | Standalone `.wasm` module | `wasm-ld` |

The default filename comes from the input stem. Use `-o` to set it explicitly. Both `--target` and `--shared` work with `build`, `ir`, `bc` and `obj`. Only `build` invokes the final linker. Cross builds and shared builds bypass the host cache and reject `--incremental`. Use `--cxx` on Linux targets only. `run` and `eval` execute on the host.

## Publish functions

The [library](../examples/shared/math.bid) uses ordinary Bid declarations.

```bid
export var add(a, b) => a + b;

export var factorial(n) => n <= 1 ? 1 : n * factorial(n - 1);
```

A shared build requires at least one exported top-level function in its input module and rejects `main`. Imported helpers, private functions, objects and methods stay internal to Bid. Native objects linked alongside Bid may expose their own symbols. Module imports, `define` and compile-time constant globals are supported. Mutable globals and dynamic global initializers are rejected.

**Pin the integer width for a stable ABI.** All exported parameters specialize to `num`. With `--num32` they accept C `int32_t` or Wasm `i32`. With `--num64` they accept C `int64_t` or Wasm `i64`, which JavaScript represents as `BigInt`. Results may be `num` at the same width, `double` or `void`. Without a width flag, automatic inference can change the ABI as the source changes.

Use an ASCII C identifier for each export. Reserved names and conflicts with native imports are rejected. Use `./build/bid ir --shared --num32 examples/shared/math.bid` to inspect the signatures. The compiler supplies any hidden recursion parameters internally. Only use trusted native code and match each signature exactly. Fatal checks such as division by zero terminate the native host process. Standalone Wasm modules trap on these errors.

## Linux

```sh
./build/bid build --shared --num32 -O2 examples/shared/math.bid -o build/math.so
./build/bid run examples/shared/main.bid --link build/math.so
```

The [client](../examples/shared/main.bid) prints `42 120`. A C caller can declare `int32_t add(int32_t, int32_t)`. Linux clients can also open a library by path with `std.ffi`. The host linker includes the Bid runtime automatically. Public calls that need it have their own allocation and cleanup scope. Nested calls restore the outer call's state on return. Libraries receive no program arguments.

For Linux ARM64 on an x64 Ubuntu 24.04 host, install `gcc-aarch64-linux-gnu libc6-dev-arm64-cross` and optionally `qemu-user` for execution. Programs and libraries that use the runtime require a matching archive. Build it once without a target LLVM installation.

```sh
cmake -S . -B build/arm64 -DBID_RUNTIME_ONLY=ON -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc
cmake --build build/arm64 --target bidrt
./build/bid build --target linux-arm64 tests/collections.bid --link build/arm64/libbidrt.a -o build/collections-arm64
qemu-aarch64 -L /usr/aarch64-linux-gnu build/collections-arm64
```

The program prints `a1b2 done`. The Linux linker accepts objects, static archives, shared libraries and C or C++ source files. Supply the matching cross C++ compiler if needed.

## Windows and macOS

```sh
./build/bid build --target windows-x64 --shared --num32 examples/shared/math.bid -o build/math.dll
./build/bid build --target windows-x64 examples/shared/main.bid --link build/math.dll -o build/shared.exe
./build/bid build --target macos-arm64 --shared --num32 examples/shared/math.bid -o build/math.dylib
./build/bid build --target macos-arm64 examples/shared/main.bid --link build/math.dylib -o build/shared-mac
```

Place the matching library beside the executable on the destination system. Both examples should print `42 120`. Windows accepts x64 COFF objects, `.a`, static or import `.lib` files and DLLs. The minimal GNU ld fallback rejects static and TLS initialization. Use MinGW-w64 for libraries requiring CRT startup.

For Intel Macs, select `macos-x64` in both commands. The macOS linker accepts matching `.o`, `.a`, `.dylib` and `.tbd` files. It targets macOS 11.0, assigns an `@rpath` install name and adds `@loader_path` to the search path. LLD writes an ad hoc signature. Handle distribution signing separately. A small link-time declaration file supplies basic system imports by default. Set `BID_MACOS_SDK` to your local SDK root to use the SDK's system library declarations.

## WebAssembly

On Ubuntu 24.04, `lld-18` provides the Mach-O and Wasm linkers. A standalone Wasm module exposes functions directly to the host and has no `_start` entry. This example needs no WASI imports.

```sh
./build/bid build --target wasm --shared --num32 -O2 examples/shared/math.bid -o build/math.wasm
node -e 'const m = new WebAssembly.Module(require("node:fs").readFileSync("build/math.wasm")); const f = new WebAssembly.Instance(m).exports; console.log(f.add(19, 23), f.factorial(5))'
```

This prints `42 120`. Standalone builds do not include libc automatically. Link Wasm objects or archives with `--link`. Use `obj --shared` to produce a reusable object. Final `.wasm` binaries cannot be linked as native shared libraries.

For a WASI command, also install `wasi-libc libclang-rt-18-dev-wasm32`. For custom installations, set `BID_WASI_LIBDIR` to the directory containing `crt1-command.o` and `libc.a`, and `BID_WASI_BUILTINS` to the path of `libclang_rt.builtins-wasm32.a`.

```sh
./build/bid build --target wasm32-wasi examples/hello.bid -o build/hello.wasm
node -e 'const fs = require("node:fs"); const { WASI } = require("node:wasi"); const w = new WASI({version:"preview1"}); const m = new WebAssembly.Module(fs.readFileSync("build/hello.wasm")); w.start(new WebAssembly.Instance(m, {wasi_snapshot_preview1:w.wasiImport}))'
```

This prints `Hello, Bid!` using Node's WASI Preview 1 interface.

## Coverage

Windows, macOS and Wasm support code that can link without the Bid POSIX runtime. This includes arithmetic, recursion and compatible native calls. Windows, macOS and WASI commands can also print. Collections, networking, threads, runtime library loading and some string operations require Linux. IR, bitcode and object files can still contain unresolved runtime references.

The [target tests](../tests/targets.cmake) and [Windows tests](../tests/windows_link.cmake) cover successful builds and diagnostics. Linux x64 ran natively, Linux ARM64 under QEMU, Windows x64 under Wine and Wasm under Node. Both macOS variants passed Mach-O and dependency checks. Execution on macOS and native Windows remains unverified. Optional checks depend on local tools.
