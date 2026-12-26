# 目标平台与动态库

[English](targets.en.md) · [命令行](cli.md) · [调用 C 和 C++ 库](native.md) · [运行时加载](ffi.md)

从 Linux 主机运行 Bid 编译器，用 `--target` 选择产物的操作系统和架构。以下命令在仓库根目录执行，假定已经按[构建说明](../README.md)生成 `build/bid`。主机上的 LLVM 18 需要包含对应的 X86、AArch64 或 WebAssembly 后端。

## 选择目标

以 `app.bid` 为输入，默认产物位于源码旁边。可用 `-o` 指定完整文件名。

| `--target` | 普通 `build` | `build --shared` | 最终链接工具 |
| --- | --- | --- | --- |
| `native`、`linux` 或省略 | 本机 ELF `app` | `app.so` | `cc` 或 `c++` |
| `linux-x64`、`linux-arm64` | 对应架构 ELF `app` | `app.so` | 与本机架构相同则用本机工具，否则用对应的 GNU 交叉工具链 |
| `windows-x64`、`windows` | PE32+ `app.exe` | `app.dll` | MinGW-w64，或 LLVM dlltool 与支持 i386pep 的 GNU ld |
| `macos-arm64`、`macos`、`mac` | Apple Silicon Mach-O `app` | `app.dylib` | `ld64.lld` |
| `macos-x64` | Intel Mach-O `app` | `app.dylib` | `ld64.lld` |
| `wasm32-wasi`、`wasm32`、`wasm` | 带 `_start` 的 WASI 命令 `app.wasm` | 由宿主实例化的 `app.wasm` | `wasm-ld` |

`ir`、`bc`、`obj` 也接受这两个选项，生成相应目标的 LLVM IR、位码和目标文件，无需最终链接器。Windows 的目标文件扩展名为 `.obj`，其他平台为 `.o`。生成目标文件后，仍需为其中的外部符号提供匹配的实现。

`run` 和 `eval` 在本机运行。交叉编译和 `--shared` 会跳过缓存，均不能与 `--incremental` 混用。Linux 目标可用 `--cxx`。所有目标都能在优化前用 `--link file.bc` 合并兼容的 LLVM 18 位码。

## 导出函数

[math.bid](../examples/shared/math.bid) 用已有的 `export` 语法定义两个入口。

```bid
export var add(a, b) => a + b;

export var factorial(n) => n <= 1 ? 1 : n * factorial(n - 1);
```

构建库时，入口文件不能声明 `main`，必须至少有一个标记为 `export` 的顶层普通函数。被导入模块的函数、对象、方法和私有辅助函数不会自动变成库入口。可以使用模块导入、`define` 和能在编译期求值的顶层常量。可变全局变量和需要运行时执行的全局初始化会报错。

**对外发布时请固定整数宽度。** 导出函数的每个参数都按 Bid `num` 实例化。默认自动推断可能因源码中的常量变化而改变整个库的 ABI。调用方需要核对参数个数、位宽和返回类型，可用 `bid ir --shared --num32 examples/shared/math.bid` 查看签名。

| Bid 类型 | 原生 C ABI | Wasm | 用途 |
| --- | --- | --- | --- |
| `num` 配合 `--num32` | `int32_t` | `i32` | 参数和返回值 |
| `num` 配合 `--num64` | `int64_t` | `i64`，JavaScript 用 `BigInt` | 参数和返回值 |
| `double` | `double` | `f64` | 仅返回值 |
| 无返回值 | `void` | 无结果 | 仅返回值 |

导出名须为可用的 ASCII C 标识符。保留符号、与 `std.native` 导入重名的符号及直接返回字符串、对象或集合的函数会被拒绝。内部递归保护参数由编译器填写。链接进来的第三方目标文件还可能带有自己的公开符号。

原生库中的整数除零、越界等不可恢复错误会终止宿主进程。独立 Wasm 模块遇到这些错误会触发 trap。请在调用边界验证输入，只加载可信库。

## Linux

```sh
./build/bid build --shared --num32 -O2 examples/shared/math.bid -o build/math.so
./build/bid run examples/shared/main.bid --link build/math.so
```

[调用方](../examples/shared/main.bid) 通过 `std.native.call("add", "i32(i32,i32)", 19, 23)` 和 `factorial(5)` 得到 `42 120`。C 调用方可以声明 `int32_t add(int32_t, int32_t)`。Linux 也可通过 [std.ffi](ffi.md) 在运行时按路径打开库。

本机链接自动提供 Bid 运行时。需要运行时的导出函数在每次调用结束时回收本次分配的内存，嵌套回调会恢复外层调用的内存和错误状态。库没有程序入口参数。部署时需一并提供依赖的共享库，并核对动态加载器的搜索路径。

### 在 x64 主机生成 Linux ARM64 程序

Ubuntu 24.04 可安装 `gcc-aarch64-linux-gnu libc6-dev-arm64-cross`，运行示例另需 `qemu-user`。涉及 C++ 时还需相应的交叉 C++ 工具链。纯计算和基础打印可以直接构建。使用集合、文件、线程等功能时，为目标平台单独构建一次运行时，再通过 `--link` 指定静态库。

```sh
cmake -S . -B build/arm64 -DBID_RUNTIME_ONLY=ON -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc
cmake --build build/arm64 --target bidrt
./build/bid build --target linux-arm64 tests/collections.bid --link build/arm64/libbidrt.a -o build/collections-arm64
qemu-aarch64 -L /usr/aarch64-linux-gnu build/collections-arm64
```

输出为 `a1b2 done`。交叉构建使用运行时的 `.so` 时，同样需要传入目标架构的 `libbidrt.a`。不要混用主机与目标平台的归档。

## Windows x64

```sh
./build/bid build --target windows-x64 --shared --num32 examples/shared/math.bid -o build/math.dll
./build/bid build --target windows-x64 examples/shared/main.bid --link build/math.dll -o build/shared.exe
llvm-readobj-18 --coff-exports build/math.dll
llvm-readobj-18 --coff-imports build/shared.exe
```

把 DLL 与 EXE 放在同一目录中运行，预期输出 `42 120`。也可链接已有的 x64 COFF 目标、静态库和导入库。涉及静态初始化、TLS 和 C++ 运行时的限制见 [Windows 链接](native.md#windows-x64)。

## macOS

Ubuntu 24.04 上的 `lld-18` 提供 Mach-O 与 Wasm 链接器。以下命令生成 macOS 11.0 起的 ARM64 产物。Intel 版本将两条构建命令的目标都改成 `macos-x64`。

```sh
./build/bid build --target macos-arm64 --shared --num32 examples/shared/math.bid -o build/math.dylib
./build/bid build --target macos-arm64 examples/shared/main.bid --link build/math.dylib -o build/shared-mac
llvm-objdump-18 --macho --dylibs-used build/shared-mac
```

支持链接匹配架构的 `.o`、`.a`、`.dylib` 和 `.tbd`。生成的库使用 `@rpath/math.dylib` 这样的安装名，程序的搜索路径包含 `@loader_path`。复制到 Mac 时将两者放在同一目录。链接器写入临时签名，正式分发仍需自行处理签名和公证。

默认链接时会写入一个只声明基础打印、内存等系统符号的临时文本文件，目标机器上的 `libSystem` 提供实现。需要完整系统库声明时，可将 `BID_MACOS_SDK` 指向本地可用的 macOS SDK 根目录。缺失的外部符号会导致链接失败。

## WebAssembly

### JavaScript 直接调用

只需 `wasm-ld`。独立模块没有启动入口，宿主通过导出表调用函数。下例不需要 WASI 导入。

```sh
./build/bid build --target wasm --shared --num32 -O2 examples/shared/math.bid -o build/math.wasm
node -e 'const m = new WebAssembly.Module(require("node:fs").readFileSync("build/math.wasm")); const f = new WebAssembly.Instance(m).exports; console.log(f.add(19, 23), f.factorial(5))'
```

预期输出 `42 120`。浏览器也可实例化该模块。该模式没有自动链接 libc，使用 `print` 等依赖外部符号的功能需要自行提供实现。合并多个模块时，先用 `obj --shared` 生成 Wasm 目标文件，再用 `--link` 链接 `.o`、`.a` 或兼容位码。已链接的 `.wasm` 不能作为原生动态库传给 `--link`。

### WASI 命令

Ubuntu 24.04 需要 `lld-18 wasi-libc libclang-rt-18-dev-wasm32`。自定义安装可设置 `BID_WASI_LIBDIR` 指向包含 `crt1-command.o` 与 `libc.a` 的目录，并设置 `BID_WASI_BUILTINS` 指向 `libclang_rt.builtins-wasm32.a` 文件。

```sh
./build/bid build --target wasm32-wasi examples/hello.bid -o build/hello.wasm
node -e 'const fs = require("node:fs"); const { WASI } = require("node:wasi"); const w = new WASI({version:"preview1"}); const m = new WebAssembly.Module(fs.readFileSync("build/hello.wasm")); w.start(new WebAssembly.Instance(m, {wasi_snapshot_preview1:w.wasiImport}))'
```

Node 的 WASI Preview 1 接口应输出 `Hello, Bid!`。

## 覆盖范围

Windows、macOS 和 Wasm 的最终链接支持无需 Bid POSIX 运行时的程序，包括基础运算、递归和兼容的原生调用。Windows、macOS 与 WASI 命令还支持基础打印。依赖 Bid 运行时的集合、网络、线程、动态加载和部分字符串操作目前需要 Linux 目标。只有生成 IR、位码或目标文件时，编译器可以保留这些外部依赖。

[目标平台测试](../tests/targets.cmake)与 [Windows 测试](../tests/windows_link.cmake)覆盖成功和失败路径。Linux x64 用本机执行，Linux ARM64 用 QEMU，Wasm 用 Node 验证。Windows x64 的示例在 Wine 下运行过。macOS 两种架构已检查 Mach-O 类型、依赖和架构匹配，尚未在 macOS 上运行验证。可选工具缺失时，部分集成测试会跳过。
