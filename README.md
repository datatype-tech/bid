# Bid

[English](README.en.md)

Bid 是一门静态类型语言，前端使用 C17，后端使用 LLVM 18 的 C API。0.5.0 支持本地包、增量编译、引用捕获、多继承、接口派发、标准库与线程。命令行和本机代码生成已在 Ubuntu 24.04 x86-64 验证。

**[中文手册目录](docs/README.md)**　[安装与入门](docs/getting-started.md) · [实战教程](docs/tutorial.md) · [语法速查](docs/grammar.md) · [标准库签名](docs/api.md) · [命令行](docs/cli.md) · [错误诊断](docs/diagnostics.md)

## 快速开始

在项目根目录构建。需要 CMake 3.20+、C17 编译器、用于链接 LLVM 的 C++ 工具链、LLVM 18 开发包。Ubuntu 24.04 对应的软件包是 `build-essential cmake llvm-18-dev zlib1g-dev libzstd-dev`。测试还使用 LLVM 18 的 `lli`、`llvm-as`、`llvm-dis` 和 C++17 编译器。各平台的链接器、运行时与可选测试工具见[目标平台与动态库](docs/targets.md)。

```sh
cmake -S . -B build -DLLVM_DIR="$(llvm-config-18 --cmakedir)"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/bid run examples/hello.bid
```

[hello.bid](examples/hello.bid) 会输出 `Hello, Bid!`。如果想从头创建项目，可以把本次构建加入当前终端的 PATH。

```sh
export PATH="$PWD/build:$PATH"
bid init hello
bid check hello
bid run hello
bid build hello -O2 -o build/hello
./build/hello
```

`bid init hello` 创建 `hello/main.bid`，保留已有文件。在 `hello` 目录内可以直接用 `bid run`。也可以用 `cmake --install build --prefix "$HOME/.local"` 将程序安装到用户的 `~/.local/bin`。

## 命令行

| 命令 | 行为 |
| --- | --- |
| `bid init [目录]` | 在指定目录或当前目录创建 `main.bid` |
| `bid check [输入]` | 进行词法、语法、名称和类型检查，不执行程序 |
| `bid check --lib [输入]` | 单独检查库模块，允许省略 `main` |
| `bid deps [输入]` | 按初始化顺序列出源码文件，包含入口，排除内置库 |
| `bid run [输入]` | 默认使用 MCJIT，遇到原生调用或显式链接输入时先链接再运行 |
| `bid-bind 接口.bind -o 模块.bid` | 按函数清单生成可导入的 Bid 模块，支持 C 和 C++ |
| `bid build [输入] [-o 路径]` | 生成并链接可执行文件，可重复使用 `--link 路径` |
| `bid obj [输入] [-o 路径]` | 输出本机 `.o` 文件，等价于 `bid build -c` |
| `bid bc [输入] [-o 路径]` | 导出 LLVM 位码，等价于 `bid build --emit-bc` |
| `bid ir [输入] [-o 路径]` | 输出 LLVM IR，等价于 `bid build --emit-ir`。默认写标准输出 |
| `bid eval '表达式'` | 求值并显示一个整数、小数、字符串或布尔值，成功退出码为 0 |
| `bid help [命令]`、`bid --version` | 查看示例、选项和编译器版本 |

输入可以是源文件、含 `main.bid` 的目录或表示标准输入的 `-`。省略输入时读取当前目录的 `main.bid`。可执行文件默认在源文件旁生成，例如 `app.bid` 生成 `app`。从标准输入构建默认生成 `a.out`，目标文件模式生成 `main.o`。编译器会拒绝覆盖入口及其导入的源文件，写入和链接成功后才替换旧产物。

```sh
bid eval '3 > 2 ? 42 : 0'
bid eval '"你好，Bid".length()'
bid eval '((x) => x * 2)(21)'
bid run -O2 examples/counter.bid
bid build examples/functions.bid -Oz -o build/functions
bid ir examples/arrays.bid -o build/arrays.ll
bid run - < examples/hello.bid
```

支持 `-O0`（默认）、`-O1`、`-O2`、`-O3`、`-Os`、`-Oz`。用 `-q` 隐藏成功提示。诊断写入标准错误，包含源文件、行号、字节列号和出错位置。用法错误返回 2，编译或链接失败返回 1。运行时程序自己的退出码也可能为 1 或 2。

Linux 下，`check` 默认缓存成功结果，`run`、`build`、`obj`、`ir`、`bc` 可复用优化后位码，`build` 与 `obj` 还共享原生目标文件。频繁修改多模块项目时可试用 `./build/bid build --incremental -O2 --cache-info examples/incremental -o build/area`。见[编译耗时实测](benchmarks/incremental.md)。使用 `--cache-info` 查看命中情况，`--no-cache` 跳过本次读写。缓存包含源码快照，默认位于用户的 `$XDG_CACHE_HOME/bid` 或 `~/.cache/bid`，两项环境变量均缺失时尝试使用 `/tmp/bid-cache-UID`。用 `BID_CACHE_DIR` 指定专用私有目录或设为空字符串禁用。详见[缓存与失效规则](docs/10-toolchain.md)。

旧命令 `bid file.bid` 仍将 IR 写到标准输出。[独立表达式](examples/main.bid) 会生成返回整数的入口，因此 `bid run examples/main.bid` 以 20 退出。要在终端看到计算结果，用 `bid eval '(2 + 3) * 4'`。

## 调用 C 和 C++ 库

[std.native](docs/native.md) 在编译期检查调用签名并生成原生调用。Linux 可链接 `.o`、`.a`、`.so` 和 C/C++ 源文件。已有 C++ 命名空间函数或重载时，使用 [bid-bind](docs/native-bind.md) 生成可导入的 Bid 模块。[示例](examples/bind/main.bid)里的调用写作 `calc.add(19, 23)`。

```sh
./build/bid run -O2 examples/native --link examples/native/add.c
./build/bid ir -O3 examples/native
./build/bid obj --target windows-x64 examples/native -o build/main.obj
```

Linux 主机还可交叉链接 Windows x64 的 `.obj`、静态或导入 `.lib` 和 `.dll`。当前限于无需 POSIX 运行时的程序。可用 `--link 文件.bc` 合并同目标 LLVM 18 位码并跨模块优化。使用前请核对[支持范围和 ABI 约定](docs/native.md)以及[性能实测](benchmarks/native_calls.md)。

## 跨平台构建与动态库

在 Linux 上可生成 Linux x64/ARM64、Windows x64、macOS ARM64/x64 和 Wasm 产物。[示例库](examples/shared/math.bid)用 `export var` 导出函数，下面的 Linux 调用示例输出 `42 120`。

```sh
./build/bid build --shared --num32 -O2 examples/shared/math.bid -o build/math.so
./build/bid run examples/shared/main.bid --link build/math.so
./build/bid build --target windows-x64 --shared --num32 examples/shared/math.bid -o build/math.dll
./build/bid build --target macos-arm64 --shared --num32 examples/shared/math.bid -o build/math.dylib
./build/bid build --target wasm --shared --num32 examples/shared/math.bid -o build/math.wasm
./build/bid build --target wasm32-wasi examples/hello.bid -o build/hello.wasm
```

Linux 目标可使用完整的 Bid 运行时。Windows、macOS 和 Wasm 最终链接限于无需 Bid POSIX 运行时的代码。不同目标需要相应工具链。详见[目标矩阵、导出 ABI 与运行示例](docs/targets.md)。

## 写一个程序

```bid
var sum(items) => {
    var total = 0;
    for (var item in items) total += item;
    return total;
}

var main() => {
    var const scores = [10, 12, 20];
    print("total = {num}\n", sum(scores));
}
```

- 用 `var` 声明定义项，用 `const` 或 `var const` 阻止重新赋值。函数参数和返回类型从代码推断。支持直接递归、相互递归和 `@tailrec` 尾递归，见[递归与递推](docs/recursion.md)。
- 支持 `if/else`、`while`、`do-while`、传统 `for`、`for (!次数)`、`for (i in arr)`、区间循环 `for (i in 1..=10)`、整数 `switch/case`、短路逻辑和三元运算。跳转可以带后置条件，如 `continue if i == 3;`。见[控制流](docs/03-control-flow.md)和[分支贯穿](tests/switch.bid)。
- 对象支持标量字段、`init`、多个实例、实例方法和静态方法。见[构造函数](examples/constructor.bid)和[两个计数器](examples/counter.bid)。
- `print` 等价于 `import("std.io").printf`。文字格式串支持 `{str}`、`{num}`、`{double}`、`{bool}`、`{byte}`、`{char}`、`{null}`，用 `{{` 和 `}}` 输出花括号。字符串支持 `echo()` 和 `length()`。输出不自动换行。

## 试用 0.5.0

```bid
define("ANSWER", 6 * 7);
var plus(base) => (n) => base + n;

var main() => {
    var add5 = plus(5);
    print("{num}\n", add5(ANSWER - 5));
}
```

| 可运行示例 | 重点 |
| --- | --- |
| [闭包](examples/closures.bid) | 按值捕获、传递和返回函数、局部递归、连续调用 |
| [嵌套对象](examples/nested.bid) | 多层实例路径和 `Workspace.Tools.Counter::label()` |
| [共享引用](examples/references.bid) | 可逃逸的引用捕获与测试注册 |
| [接口](examples/interfaces.bid) | 动态选择方法和函数、绑定方法 |
| [多继承](examples/multiple.bid) | 多个父对象的构造和 `super` |
| [异步 TCP](examples/async_net.bid) | 惰性网络 Future、`poll()`、`.await` 与取消 |
| [工作线程](examples/workers.bid) | 任务、原子累加、等待结果 |
| [单继承](examples/inheritance.bid) | `extends`、构造顺序和方法覆盖 |
| [递归与递推](examples/recursion.bid) | 阶乘、循环和尾递归计算斐波那契数、相互递归判断奇偶 |
| [注解与宏](docs/06-metaprogramming.md) | 自定义 `@annotation`、优化等级、`@inline`、`@noInline`、`@hot`、`@cold` 与 `define` |

```sh
bid run examples/closures.bid --cache-info
bid run examples/closures.bid --cache-info
bid run examples/annotations.bid
bid build -O3 examples/inheritance.bid -o build/meter
./build/meter
```

规则与限制见[函数与对象](docs/04-functions-objects.md)和[注解与宏](docs/06-metaprogramming.md)。

## 运行多文件项目

在[多文件示例](examples/modules/main.bid)里，`import("models.animal")` 引用 [models/animal.bid](examples/modules/models/animal.bid) 的对象声明。入口同时导入 [animal_impl.bid](examples/modules/animal_impl.bid)，由它用 `implement` 补全成员。JIT 和 AOT 都会输出 `animal: Milo says hello!`。

```sh
bid deps examples/modules
bid check --lib examples/modules/models/animal.bid
bid run examples/modules
bid build examples/modules -O2 -o build/animals
./build/animals
```

无包清单时默认从入口文件所在目录解析项目导入。标准输入和 `eval` 默认使用当前目录。可以用 `--root 目录` 统一指定模块根目录。名称、共享状态、初始化顺序和缺失实现的检查规则见[模块与跨文件实现](docs/05-modules.md)。

## 数值和标准库

编译器根据整数字面量和可确定的常量运算结果，为整个程序自动选择 i32 或 i64。返回 `i64` 的原生调用也会触发扩宽。可用 `--num32`、`--num64` 固定宽度。见[字面量和转换](docs/08-syntax.md)。`bid run app.bid -- one two` 可向程序传递参数。[标准库](docs/07-standard-library.md)涵盖集合、数学、测试、文本、JSON、文件、进程、网络、时间、随机数、线程与 C/C++ 互操作。

`bid run` 和 `bid build` 自带本机运行时。手动执行含库调用的 IR 或链接目标文件时可使用构建目录里的运行时库。

```sh
bid ir examples/workers.bid -o build/workers.ll
lli-18 -load=./build/libbidrt.so build/workers.ll
bid obj examples/workers.bid -o build/workers.o
cc build/workers.o build/libbidrt.a -lm -pthread -ldl -o build/workers
./build/workers
```

[原生性能对照与优化复测](benchmarks/native.md)提供 Bid 和 C 的可复跑基准、内存测试及适用范围。

## 当前边界

平台库面向 Linux。包清单 `bid.mod` 解析本地精确版本。对象和闭包等复杂依赖可复用语法树和完整程序位码，逐模块复用 IR 的范围见[工具链](docs/10-toolchain.md)。Bid 不使用 GC。[编译期内存分析](docs/11-memory.md)会自动复用并释放可证明安全的局部集合和遍历快照，无需改变语法。其他动态分配仍可能保留到线程结束，长时间运行的程序需要留意内存增长。各项暂行规则与开放问题见[语言设计](docs/language-design.md)。

## 许可证

Bid 的源代码和随附文档采用 [MIT 许可证](LICENSE)。
