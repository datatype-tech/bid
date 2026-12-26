# std.native 与原生链接

`std.native` 让 Bid 在编译时确定函数原型，在 LLVM IR 中生成直接调用。你可以把原生接口集中在一个 Bid 模块里。应用使用普通的 `import` 和函数调用，无需新增语法。已有 C 或 C++ 头文件时，参见 [bid-bind 模块生成器](native-bind.md)。

## 按场景选择接口

| 场景 | 选择 | 需要提供的内容 |
| --- | --- | --- |
| 已知 C ABI，构建时确定目标库 | `std.native.call` | 函数名、签名、链接输入 |
| 需要重用多个函数，或调用 C++ 重载 | [bid-bind](native-bind.md) | 函数清单，C++ 还需要匹配的头文件与编译器 |
| Linux 上运行时才知道动态库路径 | [std.ffi](ffi.md) | 库路径和受支持的固定签名 |

ABI 指独立编译的程序在机器码层面如何传递参数和返回值。以 `i32(i32,i32)` 为例，括号前是返回值，括号内是两个参数，三者都使用 32 位有符号整数。

## 运行一个例子

[arithmetic.bid](../examples/native/arithmetic.bid) 声明了一个 C ABI 接口。

```bid
private var native = import("std.native");

var add(a, b) => native.call("example_add", "i32(i32,i32)", a, b);
```

[main.bid](../examples/native/main.bid) 使用该模块。

```bid
var arithmetic = import("arithmetic");

var main() => {
    print("{num}\n", arithmetic.add(19, 23));
}
```

下面三种方式都调用[同一个函数](../examples/native/add.c)，输出 `42`。在 Linux 仓库根目录运行。

```sh
./build/bid run -O2 examples/native --link examples/native/add.c

cc -std=c17 -O3 -fPIC -c examples/native/add.c -o build/add.o
ar rcs build/libexample.a build/add.o
./build/bid build -O3 examples/native --link build/libexample.a -o build/add-static
./build/add-static

cc -shared build/add.o -o build/libexample.so
./build/bid build -O3 examples/native --link build/libexample.so -o build/add-shared
./build/add-shared
```

用 `./build/bid ir -O3 examples/native` 查看优化后的调用。链接普通目标文件时，调用者只知道函数原型。优化器通常能内联 Bid 的 `add` 包装函数。动态库仍通过系统动态链接机制解析，调用现场没有逐次查符号、解释签名或封装参数的循环。需要程序运行时再决定加载哪个库时，Linux 提供 [std.ffi](ffi.md)。

## 类型与检查

调用形式为 `native.call("符号", "返回类型(参数类型,...)", 参数...)`。前两个参数必须是编译期字符串字面量，签名中不加空格。一个程序中同名符号必须使用相同签名。最多支持 32 个参数。零参数写成 `i32()`。符号使用 ASCII C 标识符，入口、运行时和部分编译器使用的名字保留，具体见 [native_abi.c](../src/native_abi.c)。

| 描述 | 对应 C 接口 | Bid 规则 |
| --- | --- | --- |
| `i32` | `int32_t` | `num`，常量超界在编译期拒绝，动态窄化有运行时范围检查 |
| `i64` | `int64_t` | `num`，较窄参数按符号扩展。返回 i64 会触发程序自动选用 64 位整数，显式 `--num32` 会报错 |
| `f64` | `double` | `double`，需要时使用 `double(x)` 显式转换 |
| `str` | `const char *` | 仅作输入，UTF-8，以零字节结束，只在该次调用期间有效 |
| `void` | `void` | 仅作返回类型 |

`bid check` 检查调用声明、参数数量、类型、同名冲突和可确定的整型越界。普通的机器码库常常缺少完整类型信息，链接成功也无法保证签名正确。建议用 `bid-bind --header ... --verify ...` 生成 C 头文件断言，或用 `--cpp` 生成按函数指针类型检查重载的 C++17 适配文件。外部函数不得修改、释放或保留字符串指针。原生调用不能在 Bid 工作线程回调中使用。

**只编译和链接可信的库、源码和位码。** 原生库在进程内运行，可以访问程序内存。错误的 ABI 声明、库里的越界访问或不符合约定的指针使用仍可能破坏内存。指针返回、对象布局、可变参数、回调和 C++ 实例方法需要库方封装。C++ 异常不得穿过 Bid 栈帧。

## 链接与构建

要从 Bid 源码构建库，使用 `bid build --shared --num32` 并在入口模块中声明 `export var` 函数。导出 ABI、各平台工具和完整用例见[目标平台与动态库](targets.md)。

| 目标 | 输入 | 产物 |
| --- | --- | --- |
| Linux x64、ARM64 | `.o`、`.a`、`.so`、`.so.1` 等版本库，以及 `.c`、`.cc`、`.cpp`、`.cxx`、`.C` | ELF 可执行文件、`.o`、`.so` |
| Windows x64 交叉编译 | x64 COFF `.obj`、`.o`、`.lib` 静态库或导入库、`.a`、`.dll` | PE32+ `.exe`、COFF `.obj`、`.dll` |
| macOS ARM64、x64 | 匹配架构的 `.o`、`.a`、`.dylib`、`.tbd` | Mach-O 程序、`.o`、`.dylib` |
| Wasm32 | Wasm `.o`、`.a` | WASI 命令、独立 `.wasm` 模块、`.o` |
| LLVM 18 | 同目标 `.bc` 位码 | 文本 IR、位码、目标文件或可执行文件 |

- 每个 `--link` 接受一个文件路径，最多 128 个，路径相对于当前工作目录。
- 除了 `.bc`，表中的链接输入只适用于 `build` 最终链接和本机 `run`。要单独导出 `.o` 或 `.obj`，请用 `bid obj` 保留外部调用，最后自行链接。机器码文件按给定顺序交给链接器，静态库通常放在调用它的文件后面。Linux 本机使用 `cc` 编译 C17，使用 `c++` 编译 C++17。跨 Linux 架构时使用目标对应的 GNU 工具链。指定 C++ 源文件时自动选择 C++ 链接器。已有 C++ 目标文件或归档时可用 `--cxx`。
- Linux 的 `run` 遇到原生调用或显式链接输入时会链接临时可执行文件，转发 `--` 后的参数并等待退出。未解析的符号会在链接时报错。普通 Bid 程序继续使用 MCJIT。
- Linux 链接共享库时使用其绝对路径，并为通常的库目录添加运行时搜索路径。含 `:` 或 `$` 的目录不加入搜索路径。部署时需同时提供相应库和依赖，并确认目标机器的搜索路径。请只使用可信目录。
- 普通构建可命中 Bid 目标文件缓存，每次仍会链接本次指定的库。直接传入 C/C++ 源文件时每次都会重编译它。频繁构建时可预先生成目标文件或静态库，头文件变化后需重新编译这些文件。输出不会覆盖直接链接输入，链接失败时保留原有产物。

### 检查链接失败

- `bid check --lib examples/native/arithmetic.bid` 能检查 Bid 端的声明。链接库找不到 `example_add` 时，只有进入最终链接的命令才会报告未解析的符号。
- 在 Linux 上，可以用 `nm -g build/libexample.a` 或 `nm -D build/libexample.so` 检查上面例子中的符号。C++ 的符号可能包含编译器特有的修饰信息，建议用 [bid-bind](native-bind.md) 为指定重载生成 C ABI 入口。
- `--link` 需要实际文件路径。要用 `-L`、`-l` 或其他链接器参数，先运行 `bid obj` 再手动链接。涉及 Bid 运行时的例子见[命令行参考](cli.md)。

## LLVM 位码和跨语言优化

导出完整程序可使用 `bid bc` 或 `bid build --emit-bc`。位码中的外部声明仍须在最终链接时提供实现。若有相同目标的 LLVM 18 位码库，`--link file.bc` 会在优化之前合并，编译器可内联库函数并折叠常量。有 Clang 18 时，可用下面的命令生成位码。请从仓库根目录运行。

```sh
clang-18 -O2 -emit-llvm -c examples/native/add.c -o build/add.bc
```

只有 LLVM 18 工具时，也可以使用 `llvm-as-18` 把相同示例中的整数加法组装成位码。这条路径可以直接测试跨模块优化。

```sh
llvm-as-18 -o build/add.bc <<'IR'
define i32 @example_add(i32 %x, i32 %y) {
    %sum = add i32 %x, %y
    ret i32 %sum
}
IR
```

选择上面任意一种方式生成 `build/add.bc` 后，运行以下命令。程序输出 `42`。查看 `main` 的 IR 时，可检查是否已把 `example_add(19, 23)` 折叠为常量。

```sh
./build/bid ir -O3 --link build/add.bc examples/native
./build/bid bc -O3 --link build/add.bc examples/native -o build/combined.bc
./build/bid build -O3 --link build/add.bc examples/native -o build/combined
./build/combined
```

位码需与 Bid 的目标三元组、数据布局和函数调用约定匹配。库不能声明或定义外部 `main` 函数，也不能使用 `bid_` 或 `bid.` 开头的外部函数名。位码输入会停用缓存，不与 `--incremental` 同用。[集成测试](../tests/bitcode.cmake)用 LLVM 18 汇编器生成位码，并检查常量调用的内联结果、冲突声明和非法文件。

## Windows x64

在 Linux x86-64 上生成 Windows 控制台程序。已有 Windows 库时，只要它提供示例所需的 `example_add` 符号，直接用对应文件替换下文的 `build/example.lib` 或 `build/example.dll` 即可。

如果没有 Windows 库，可用上节 `llvm-as-18` 的示例生成未指定目标平台的 `build/add.bc`。再用以下命令生成测试用静态库和 DLL。这里需要支持 `i386pep` 的 GNU ld。这个 DLL 仅包含整数运算，没有初始化代码。已有依赖 Linux 平台接口的位码不能直接这样转换。

```sh
llc-18 -mtriple=x86_64-w64-windows-gnu -filetype=obj build/add.bc -o build/example.obj
llvm-lib-18 /out:build/example.lib build/example.obj
ld -mi386pep --dll -e 0 --export-all-symbols build/example.obj -o build/example.dll
```

生成 Bid 目标文件、静态链接版本和依赖 DLL 的版本，再查看动态版本的导入表。

```sh
./build/bid obj --target windows-x64 examples/native -o build/main.obj
./build/bid build --target windows-x64 examples/native --link build/example.lib -o build/app.exe
./build/bid build --target windows-x64 examples/native --link build/example.dll -o build/app-dll.exe
llvm-readobj-18 --coff-imports build/app-dll.exe
```

导入表中应出现 `example.dll` 和函数名 `example_add`。发布 `app-dll.exe` 时可把该 DLL 放在同一目录。

- 目标使用 `x86_64-w64-windows-gnu`。优先使用 MinGW-w64 交叉链接器。没有 MinGW 时，可用 `llvm-dlltool-18` 和支持 `i386pep` 的 GNU ld 生成带最小启动代码的控制台程序。简化路径拒绝需要静态初始化或线程局部存储初始化的目标文件。优先使用与目标工具链匹配的导入库。动态链接的程序运行时还需要相应 DLL。
- C++ 适配源文件和库需预先用兼容的 Windows 工具链编译，再把目标文件、库传给 Bid。MSVC 和 MinGW 的 C++ 接口与运行时不能假定兼容。涉及不同工具链时建议在 DLL 边界导出 C ABI。
- 当前可执行文件支持无需 Bid 的 POSIX 运行时的程序，如基本计算、打印及上述原生调用。使用平台库、集合等运行时功能时，交叉链接会报错。Windows 目标暂时禁用缓存、增量构建和 `--cxx`。尚无 Windows 宿主版编译器。
- [Windows 集成测试](../tests/windows_link.cmake)生成实际库和可执行文件，核对文件头、入口、导出表及导入表。示例已通过 Wine 执行，尚未在原生 Windows 上验证。

参见 [Linux 集成测试](../tests/native.cmake)、[原生调用性能对照](../benchmarks/native_calls.md)。
