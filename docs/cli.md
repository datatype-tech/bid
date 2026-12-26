# 命令行参考

Bid 0.5.0 使用 `bid <命令> [选项] [输入]`。下文假定你已在 Linux 仓库根目录完成[构建](../README.md)。把 `build/` 加入当前终端的 `PATH` 后，可以直接调用 `bid` 和 `bid-bind`。

```sh
export PATH="$PWD/build:$PATH"
bid --version
bid help build
bid-bind --help
```

## 常用命令

| 目的 | 命令 | 结果 |
| --- | --- | --- |
| 建立项目 | `bid init build/hello-demo` | 创建目录和 `main.bid`，拒绝覆盖已有入口 |
| 检查程序 | `bid check examples/hello.bid` | 检查语法、导入和类型，无需链接或运行 |
| 查询原生绑定用法 | `bid-bind --help` | 查看独立工具的函数清单、输出文件和头文件验证选项，详见 [C/C++ 绑定生成器](native-bind.md) |
| 检查库 | `bid check --lib examples/native/arithmetic.bid` | 允许模块没有 `main` |
| 列出依赖 | `bid deps examples/modules` | 按初始化顺序列出 Bid 源文件，入口在最后 |
| 运行程序 | `bid run examples/hello.bid` | 输出 `Hello, Bid!` 并返回程序的退出状态 |
| 计算表达式 | `bid eval '((x) => x * 2)(21)'` | 输出 `42` 并换行 |
| 编译可执行文件 | `bid build -O2 examples/hello.bid -o build/hello` | 生成并链接本机程序 |
| 查看 LLVM IR | `bid ir examples/hello.bid` | 在标准输出打印可读的中间表示 |
| 导出 LLVM 位码 | `bid bc examples/hello.bid -o build/hello.bc` | 保存二进制 LLVM 模块 |
| 导出目标文件 | `bid obj examples/hello.bid -o build/hello.o` | 保存尚未链接的机器码 |

`bid` 不带参数时显示帮助。`bid --help` 列出全部命令，`bid run --help` 与 `bid help run` 均显示单个命令的帮助。`-h` 和 `-V` 分别是帮助和版本的简写。`-v` 也显示版本。

## 输入与参数

`check`、`deps`、`run`、`build`、`ir`、`bc` 和 `obj` 省略输入时，读取当前目录的 `main.bid`。传入目录时，读取其中的 `main.bid`。`init` 省略目录时在当前目录创建入口。`eval` 需要一个表达式，通常用外层单引号避免 shell 解释括号、空格或 `*`。

下面的命令读取标准输入中的程序，并传入两个参数。程序输出 `--name = two words`。

```sh
bid run - -- --name "two words" <<'BID'
var process = import("std.process");

var main() => {
    print("{str} = {str}\n", process.arg(1), process.arg(2));
}
BID
```

- `-` 表示从标准输入读取源码。也可以使用 `bid run - < examples/hello.bid`。
- 运行程序时，把编译选项和输入放在 `--` 之前。**要转交参数，必须先写出输入**。例如当前目录项目使用 `bid run . -- --name Alice`。`process.arg(0)` 是程序名或源码路径。详见[进程参数](platform.md)。
- 文件名以短横线开头时，建议使用 `./-demo.bid` 这样的路径。含空格的路径需要引号。
- 对于只含一个整数表达式的源文件，`run` 把表达式值用作退出状态。例如 `bid run examples/main.bid` 以 `20` 退出。要直接查看标量值，使用 `bid eval '4 * 5'`。

### 模块根与依赖

文件入口的模块根默认为入口所在目录。标准输入和 `eval` 默认使用当前工作目录。`--root 目录` 指定一个已存在的模块根，同时影响 `bid.mod` 的查找。它不会修改当前工作目录，也不会修改 `-o` 和 `--link` 的相对路径基准。

```sh
bid deps examples/modules
bid check --lib --root examples/modules examples/modules/animal_impl.bid
bid eval --root examples/incremental 'import("geometry").square(5)'
```

第一条命令输出下列顺序。`deps` 解析语法与导入关系，不列出内置标准库、外部 C 库或 `bid.mod`。需要检查类型时请另运行 `bid check`。第三条命令输出 `25`。本地包的目录规则见[模块与跨文件实现](05-modules.md)。

```text
examples/modules/models/animal.bid
examples/modules/animal_impl.bid
examples/modules/main.bid
```

## 输出格式

`-o 路径`、`--output 路径` 和 `--output=路径` 都可指定产物位置。以下默认文件名以输入 `app.bid` 为例。

| 方式 | 等价命令 | Linux 默认输出 | Windows x64 默认输出 |
| --- | --- | --- | --- |
| `bid build app.bid` | — | `app` | `app.exe` |
| `bid ir app.bid` | `bid build --emit-ir app.bid` | 标准输出 | 标准输出 |
| `bid bc app.bid` | `bid build --emit-bc app.bid` | `app.bc` | `app.bc` |
| `bid obj app.bid` | `bid build -c app.bid` 或 `--emit-obj` | `app.o` | `app.obj` |

加上 `--shared` 后，Linux 生成 `app.so`，Windows 生成 `app.dll`，macOS 生成 `app.dylib`。macOS 普通程序默认名为 `app`。Wasm 命令和独立模块均为 `app.wasm`。完整目标列表、工具链及示例见[目标平台与动态库](targets.md)。

Windows 列需额外指定 `--target windows-x64`。默认产物位于入口文件旁。从标准输入构建时，Linux 在当前目录生成 `a.out`、`main.bc` 或 `main.o`，Windows 目标则生成 `main.exe`、`main.bc` 或 `main.obj`。只有文本 IR 支持 `-o -`。直接执行 `bid app.bid` 会输出 IR，要运行文件请显式写 `run`。

输出目录需已存在。编译器拒绝覆盖源码、所加载的包清单和直接链接输入，已有输出路径必须是普通文件。生成或链接失败时，旧产物仍可能存在。脚本应检查退出码后再运行新程序。

```sh
bid build -O2 examples/hello.bid -o build/hello && ./build/hello
bid ir -O2 examples/hello.bid -o build/hello.ll
bid bc -O2 examples/hello.bid -o build/hello.bc
bid obj -O2 examples/hello.bid -o build/hello.o
```

### 从目标文件链接

如果程序使用 Bid 运行时，单独的 `.o` 仍包含对运行时函数的引用。在 Linux 上可以用同一次构建生成的 `libbidrt.a` 手动链接。命令中的静态库位于引用它的目标文件之后。

```sh
bid obj examples/workers.bid -O2 -o build/workers.o
cc build/workers.o build/libbidrt.a -lm -pthread -ldl -o build/workers
./build/workers
```

上例输出 `10 terms, total = 110`。仅需要可执行文件时，可用 `bid build` 直接链接编译器内置的运行时。额外的 C/C++ 库通过 `--link` 指定。

## 编译选项

| 选项 | 适用命令 | 行为 |
| --- | --- | --- |
| `-O0`、`-O1`、`-O2`、`-O3` | `run`、`eval`、`build`、`ir`、`bc`、`obj` | 默认 `-O0`。可先用 `-O2` 测试常规优化，再测 `-O3` |
| `-Os`、`-Oz` | 同上 | 以代码大小为优化目标 |
| `--root 目录` | `init` 以外的编译器命令 | 指定模块根目录，也可写 `--root=目录` |
| `--lib` | `check` | 检查可导入模块，允许省略入口 |
| `-o 文件`、`--output 文件` | `build`、`ir`、`bc`、`obj` | 指定唯一输出文件 |
| `--num32`、`--num64` | `check`、`run`、`eval`、`build`、`ir`、`bc`、`obj` | 固定整个程序的整数宽度，二者互斥。省略时自动推断 |
| `--cache-info`、`--no-cache` | `check`、`run`、`build`、`ir`、`bc`、`obj` | 前者报告命中情况，后者跳过本次读写 |
| `--incremental` | Linux `build` 可执行文件 | 复用可分离的导入模块目标文件，需启用缓存才能生效 |
| `--link 路径` | `build`、`run` | 每次指定一个库、源码或目标文件，可重复使用 |
| `--link 文件.bc` | `build`、`run`、`ir`、`bc`、`obj` | 合并同目标 LLVM 位码，停用缓存，与 `--incremental` 互斥 |
| `--cxx` | Linux `build`、`run` | 用 C++ 工具链链接。直接提供 C++ 源文件时会自动选择 |
| `--target 平台` | `build`、`ir`、`bc`、`obj` | 选择 Linux、Windows、macOS 或 Wasm 目标。交叉编译停用缓存，与 `--incremental` 互斥 |
| `--shared` | `build`、`ir`、`bc`、`obj` | 导出入口模块的 `export` 函数，无 `main`。停用缓存，与 `--incremental` 互斥 |
| `-q`、`--quiet` | 通用 | 隐藏创建、检查、生成成功的提示，保留诊断和程序自己的输出 |

`--num32` 还会改变混合数值运算的规则，详见[数值和转换](08-syntax.md)。优化与缓存的选择见[编译器与工具链](10-toolchain.md)。原生库路径、平台限制和调用约定见[原生链接](native.md)。随项目构建的 [bid-bind](native-bind.md) 可从显式函数清单生成普通 Bid 模块。

## 退出状态与诊断

`0` 表示命令成功。命令行用法错误返回 `2`，读写、编译或链接失败通常返回 `1`。`run` 还会传回程序自身的退出状态，因此仅凭 `1` 或 `2` 无法判断失败发生在哪一层。诊断和缓存提示写入标准错误。

例如 `bid eval '1/0'` 在编译期报告除零。`<eval>` 代表命令行表达式，`1:3` 表示第 1 行、第 3 个字节。行号和字节列号均从 1 开始，中文字符可能占多个字节。

```text
<eval>:1:3: error: integer division by zero
  | 1/0
  |   ^
```

### 常见故障

语言本身的语法、类型、闭包和越界报错，见[读懂编译错误](diagnostics.md)。

| 现象或诊断片段 | 检查方法 |
| --- | --- |
| 看到 `target triple` 和 `define`，没有程序输出 | 已进入 IR 模式。改用 `bid run 文件.bid` |
| `missing entry point` | 可执行项目需要 `main`。只检查库文件时加 `--lib` |
| `unknown module` | 对照错误中的期望路径检查文件名和模块根，用 `bid deps` 验证导入顺序 |
| `optimization not applicable` | `check` 和 `deps` 不生成机器码。移除 `-O2` 等优化选项 |
| `eval expects a scalar expression` | 使用标量表达式。对于数组、对象等值，可取元素或字段后再求值 |
| `this command does not write a file` | `run` 和 `check` 不接收 `-o`。需要可执行文件时改用 `build` |
| `cannot run 'cc'` 或 `cannot run 'c++'` | 检查当前终端的 `PATH` 和本机编译工具链 |
| `undefined reference` | 检查 `--link` 的输入、符号名、静态库顺序。使用 C++ 时同时核对适配文件和库版本 |
| `cache disabled` | 确认启用了文件输入和本机目标，检查 `BID_CACHE_DIR`、目录权限及是否传入了位码 |
| `POSIX Bid runtime` | Windows、macOS 和 Wasm 最终链接仅支持无需该运行时的程序，详见[目标范围](targets.md) |

更多正向和错误路径可查阅[命令行回归测试](../tests/cli.cmake)。
