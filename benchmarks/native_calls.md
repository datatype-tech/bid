# 原生库调用的开销

[测试脚本](native_calls.py)比较两个调用者。Bid 用 `std.native.call`，C 用普通函数声明。两者链接同一份 C17 目标代码，分别测试静态库和共享库。

## 复测

在 Linux 项目根目录执行以下命令。需要 Python 3、C 编译器、`ar` 和 `nm`。

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR="$(llvm-config-18 --cmakedir)"
cmake --build build/release -j4
python3 benchmarks/native_calls.py
```

[已记录的样本](native_calls.csv)可用于核对下表。脚本将每轮的用户态 CPU 时间和墙钟时间写入 `build/native_calls.csv`。运行前会检查优化后的 LLVM IR，要求 `main` 直接调用 `nc_step`，并确认没有 `dlsym` 和 `bid_ffi_` 调用。随后通过 `nm` 检查静态链接产物中已定义该符号，动态链接产物中保留外部引用。

## 测量方法

从 42 开始，连续调用 5,000 万次函数。每次调用传入上一次的结果和 17，返回两数之和对 1,000,003 取模的结果。所有输入和输出都为有符号 32 位整数。每次运行都核对输出 `997495`。

库单独编译为位置无关代码，关闭链接时优化，以保留跨库调用。四种组合各预热一次，再轮流正序、逆序测量 7 次。统计整个子进程的用户态 CPU 时间中位数，包含启动、循环、库内运算和一次输出，排除编译与链接耗时。

## 实测结果

环境为 Linux x86-64、AMD EPYC 7A23、Bid 0.5.0（LLVM 18.1.3）和 GCC 13.3.0。双方使用 `-O3`，Bid 显式指定 `--num32`。

| 链接方式 | Bid 中位数 | C 中位数 | Bid / C 耗时 |
| --- | ---: | ---: | ---: |
| 静态库 `.a` | 76.782 ms | 94.854 ms | 0.809 |
| 共享库 `.so` | 136.894 ms | 136.399 ms | 1.004 |

用 `objdump -d --disassemble=main` 检查了这四个程序。静态链接时，Bid 和 C 的循环体每轮都只调用一次 `nc_step`。动态链接时两者都通过 `nc_step@plt` 调用。Bid 代码里的 `step` 包装函数已经内联。

两种编译器生成的循环指令和布局存在差异。这里的比值适用于这个小型整数函数，不能推断其他库的性能。未测 Windows、C++ 适配函数、字符串传递或库内分配。
