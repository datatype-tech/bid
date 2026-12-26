# 安装与第一个程序

本页使用 Bid 0.5.0 和 Linux 终端。从仓库根目录执行命令。已经装好 `bid` 的读者可以从“运行一条表达式”开始。

## 准备编译环境

编译器前端使用 C17，后端通过 LLVM 18 的 C API 生成机器码。构建需要 CMake 3.20 或更新版本、C 和 C++ 工具链、LLVM 18.x 开发包。C++ 工具链用于链接 LLVM，也用于编译 C++ 库适配文件。完整测试还会运行 `lli`、`llvm-as`、`llvm-dis` 等工具。

在 Ubuntu 24.04 上可使用下列包。

```sh
sudo apt install build-essential cmake llvm-18-dev zlib1g-dev libzstd-dev
```

先核对版本和配置目录。若系统只提供不带版本后缀的 `llvm-config`，请先确认其主版本是 18，再相应替换命令。

```sh
cmake --version
llvm-config-18 --version
llvm-config-18 --cmakedir
```

## 构建与自检

```sh
cmake -S . -B build -DLLVM_DIR="$(llvm-config-18 --cmakedir)"
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
export PATH="$PWD/build:$PATH"
bid --version
bid-bind --help
```

`build/bid` 是编译器，`build/bid-bind` 用于生成 [C 和 C++ 绑定模块](native-bind.md)。`--parallel 4` 表示同时执行最多四个构建任务，内存不足时可以减小该数字。测试输出里的 `Skipped` 表示该环境没有实际执行相应检查，例如系统不允许建立本机 TCP 连接。需要检查失败原因时，从输出中第一条失败的用例开始。

上面的 `export` 只作用于当前终端及其子进程。若希望安装到自己的用户目录，可以执行以下两行，然后把第二行加入所用 shell 的启动文件。

```sh
cmake --install build --prefix "$HOME/.local"
export PATH="$HOME/.local/bin:$PATH"
```

## 运行一条表达式

```sh
bid eval '6 * 7'
bid eval '7 / 2'
bid eval 'double(7) / 2'
```

依次输出 `42`、`3` 和 `3.5`。两个整数做除法会向零截断。先将其中一个操作数转成浮点数就能保留小数部分。表达式外的单引号由 shell 处理，可防止 `*` 被展开成文件名。

## 创建项目

选用一个还没有 `main.bid` 的目录。下文使用 `build/first-bid`，已有该文件时 `init` 会拒绝覆盖。

```sh
mkdir -p build
bid init build/first-bid
bid check build/first-bid
bid run build/first-bid
```

运行时应看到 `Hello, Bid!`。传入目录时会读取该目录中的 `main.bid`。打开刚生成的文件，可以看到以下程序。

```bid
var main() => {
    var const name = "Bid";
    print("Hello, {str}!\n", name);
}
```

- `var main()` 定义不接收参数的入口函数。`=>` 后面的花括号包含执行语句。
- `var const name` 声明一个只读的名字。编译器从初值推断出 `str` 类型。
- `{str}` 对应后面的字符串，`\n` 输出换行。语句末尾需要分号。
- 尝试把 `name` 的初值改成 `42`，再执行 `bid check build/first-bid`。编译器会指出占位符与数值类型不符。将 `{str}` 改成 `{num}` 即可。继续下文前可直接换成下面的程序。

## 拆成两个文件

新建 `build/first-bid/price.bid`，把计算放进这个文件。这里使用整数表示分，避免用浮点数表示金额。

```bid
var subtotal(unit_cents, quantity) => unit_cents * quantity;
```

将 `build/first-bid/main.bid` 的内容替换为以下程序。

```bid
var price = import("price");

var main() => {
    var cents = price.subtotal(350, 3);
    print("total = {num} cents\n", cents);
}
```

`import("price")` 通过模块根目录定位 `price.bid`。下面分别检查无入口的模块、查看依赖顺序、检查完整项目并运行。

```sh
bid check --lib build/first-bid/price.bid
bid deps build/first-bid
bid check build/first-bid
bid run build/first-bid
```

`deps` 先列出 `price.bid`，再列出 `main.bid`。程序输出 `total = 1050 cents`。这里的乘法只用于演示。处理外部输入时，先限制数量和单价的范围，见[整数宽度与溢出](08-syntax.md)。

## 生成可执行文件

```sh
bid build -O2 build/first-bid -o build/receipt && ./build/receipt
```

`-O2` 选择优化等级，`-o` 指定输出路径。`&&` 让 shell 只在构建成功时运行产物。若编译失败，磁盘上可能仍有上次构建成功时的文件。

## 下一步

- 想写一个完整工具，可以跟着[实战教程](tutorial.md)读取并检查 JSON 文件。
- 想学习语言规则，从[值与类型](02-values-types.md)和[控制流](03-control-flow.md)开始。
- 需要向程序传参、选择构建格式或查错误提示，查看[命令行参考](cli.md)。
- 从 Linux 交叉构建 ARM64、Windows、macOS 和 Wasm 产物，或导出动态库时，请查看[目标平台与动态库](targets.md)。
