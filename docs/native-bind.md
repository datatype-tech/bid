# 用 bid-bind 把 C 和 C++ 函数导入 Bid 模块

`bid-bind` 读取你选定的函数清单，生成使用 [std.native](native.md) 的普通 Bid 模块。应用只需导入模块并调用函数。清单显式列出需要支持的函数和签名，工具不会遍历整个头文件或猜测二进制库的参数。

## 运行 C++ 示例

以下命令在 Linux 项目根目录执行，需要已构建的 `bid`、`bid-bind`、C++17 编译器和 `ar`。示例先把 [calculator.cpp](../examples/bind/calculator.cpp) 编译为独立静态库。已有库的用户可以直接提供库文件和匹配的头文件。

```sh
mkdir -p build/bind-demo
cp examples/bind/* build/bind-demo/
cd build/bind-demo
c++ -std=c++17 -O2 -c calculator.cpp
ar rcs libcalc.a calculator.o
../bid-bind calculator.bind -o calc.bid --header calculator.hpp --cpp adapter.cpp
../bid build -O2 main.bid --cxx --link adapter.cpp --link libcalc.a -o app
./app
```

[示例清单](../examples/bind/calculator.bind)为同一个 C++ 函数的两个重载分别取名。

```text
add       calculator::add   i32(i32,i32)
add_real  calculator::add   f64(f64,f64)
```

生成后，[应用](../examples/bind/main.bid)中的调用只用 Bid 语法，输出 `42 2.5`。

```bid
var calc = import("calc");

var main() => {
    print("{num} {double}\n", calc.add(19, 23), calc.add_real(2.0, 0.5));
}
```

`--cpp` 生成一个 C++17 翻译单元，每个导出函数有固定 C ABI。编译器按函数指针类型选择重载，参数和返回值精确匹配头文件声明。适用于自由函数、命名空间函数和公有静态方法。若函数抛出异常，适配层向标准错误写出函数名并以失败状态结束进程，异常不会穿过 Bid 栈帧。需要可恢复错误时，库应暴露返回状态码的接口。

可以在 `build/bind-demo` 目录运行 `../bid ir -O2 main.bid` 和 `objdump -d app` 检查调用路径。在本次 Linux x86-64、LLVM 18、GCC 13.3 的构建中，Bid 导出的包装函数已被内联，`main` 直接调用两个 `bnd_` 开头的符号。声明为 `noexcept` 的浮点重载通过一条尾跳转进入库函数，整数重载保留直接调用和异常处理路径。不同目标平台、优化等级和库声明可能改变生成结果。

导出符号包含模块文件名、ABI 签名和 Bid 函数名。签名变化后，误用旧适配文件会导致链接失败。链接多个生成模块时应使用不同的文件基名。链接静态库时，引用它的适配文件应排在库前。已编译的 C++ 库仍须与所选 C++ 工具链、头文件及目标平台 ABI 兼容。跨平台时应使用目标平台的编译器把适配文件编成目标文件，再与该平台的库一起链接。

### 复用已编译的适配文件

在 `build/bind-demo` 目录中，可先编译一次适配文件。之后只改动 Bid 代码时，直接链接该目标文件和 C++ 库即可。

```sh
c++ -std=c++17 -O2 -c adapter.cpp -o adapter.o
../bid run -O2 main.bid --cxx --link adapter.o --link libcalc.a
```

这条命令也输出 `42 2.5`。若头文件、签名或清单发生变化，重新生成并编译适配文件。如果只是把清单中的函数名改成另一个同签名的函数，旧的目标文件可能仍能链接，但会继续调用原函数。

## 直接调用 C 函数

以下步骤从仓库根目录开始。若刚执行了 C++ 示例，先用 `cd ../..` 返回仓库根目录。此处使用 [add.c](../examples/native/add.c) 中的 C 函数 `example_add` 和现有 [main.bid](../examples/native/main.bid)。为便于复现，命令会在 `build/c-bind-demo` 中写一个声明文件。实际项目应直接使用库提供的头文件。

```sh
mkdir -p build/c-bind-demo
cp examples/native/add.c examples/native/main.bid build/c-bind-demo/
cd build/c-bind-demo
printf '%s\n' '#include <stdint.h>' 'int32_t example_add(int32_t, int32_t);' > add.h
printf '%s\n' 'add example_add i32(i32,i32)' > add.bind
../bid-bind add.bind -o arithmetic.bid --header add.h --verify check.c
cc -std=c17 -fsyntax-only check.c
../bid build -O2 main.bid --link add.c -o app
./app
```

`arithmetic.add(19, 23)` 的输出为 `42`。`--header` 和 `--verify` 配对使用，生成包含 C17 编译期断言的 `check.c`。如果函数的返回值或参数类型与头文件不符，编译该文件时会报告错误。验证后无需链接 `check.c`。也可只执行 `../bid-bind add.bind -o arithmetic.bid`，此时需自行确认声明与实际库一致。两种方式均直接调用 C 符号。

## 生成文件和退出状态

| 命令形式 | 产物 |
| --- | --- |
| `bid-bind api.bind -o api.bid` | 生成直接调用 C 符号的模块 |
| `bid-bind api.bind -o api.bid --header api.h --verify check.c` | 额外生成用于验证声明的 C 文件 |
| `bid-bind api.bind -o api.bid --header api.hpp --cpp adapter.cpp` | 生成调用适配符号的模块及需要编译链接的 C++ 源文件 |

`bid-bind` 只生成文件。C/C++ 编译器会在之后的验证或构建步骤检查头文件。生成成功返回 `0`，读取清单、解析或写入失败返回 `1`，命令行选项错误返回 `2`。用 `bid-bind --help` 查看参数组合。

## 清单格式和限制

- 每行依次为 Bid 函数名、目标函数名和签名，字段间用空格或制表符分隔，签名内不留空格。支持空行和 `#` 行内注释。零参数示例为 `value get_value i64()`。
- Bid 导出名不能重复。C 接口须使用合法的原生符号名，C++ 名称可以用 `::` 分隔命名空间，如 `calculator::add`。
- 参数最多 32 个。`i32`、`i64`、`f64` 对应 `int32_t`、`int64_t`、`double`。仅参数可用的 `str` 对应 `const char *`，函数不得修改、释放或在返回后保留该指针。仅返回类型可用 `void`。
- 目标接口应使用普通函数调用约定。对象、引用、可变参数、模板实例、指针返回值和自定义结构体需要库作者先提供符合上述签名的封装。不匹配的二进制文件可能导致程序崩溃，请使用可信的头文件和库。
- 输出模块文件名须为标识符加 `.bid`，内部别名 `_native` 和 `main` 不可用作导出名。生成器会检查文件首行的生成标记，可以更新之前生成的文件，拒绝覆盖没有该标记的普通源码。请将手写代码放在独立文件中。
- `--header` 的路径会写入生成的 `#include`，通常相对于生成的 `.c` 或 `.cpp` 文件目录解析。支持 ASCII 字母、数字、空格和 `_+-./`。输出文件名的后缀必须匹配所选模式，`--verify` 用 `.c`，`--cpp` 用 `.cpp`。

完整正向、负向和异常边界测试见 [bind.cmake](../tests/bind.cmake)。
