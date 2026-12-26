# Bid 语言手册

[English overview](../README.en.md)

**适用版本 0.5.0**　本文档随项目保存在本地。打开任意章节即可阅读。示例使用 UTF-8 和 Linux 终端，默认从仓库根目录执行命令。使用裸命令 `bid` 和 `bid-bind` 前，先完成[构建与环境设置](getting-started.md)。

第一次使用 Bid，可以从[安装与第一个程序](getting-started.md)开始，再跟着[成绩统计工具](tutorial.md)写一个完整的多文件项目。已经在使用 Bid 的读者，可以直接查[语法速查](grammar.md)、[标准库函数签名](api.md)或[命令行参考](cli.md)。

## 学习路径

| 章节 | 读完可以做什么 |
| --- | --- |
| [安装与第一个程序](getting-started.md) | 检查 LLVM 版本、构建编译器、创建并运行两个文件组成的项目 |
| [认识 Bid](01-overview.md) | 读懂入口、类型推断、函数和循环，区分检查、运行和构建 |
| [值与类型](02-values-types.md) | 选择整数、浮点数、字符和数组，判断赋值会复制数据还是共享资源 |
| [词法与表达式](08-syntax.md) | 查关键字、字面量、运算优先级、整数扩宽与溢出规则 |
| [作用域与控制流](03-control-flow.md) | 写分支、条件跳转、区间循环、快照遍历和 `switch` |
| [递归、尾递归与递推](recursion.md) | 从阶乘、最大公约数和斐波那契数列理解递归，使用 `@tailrec`，排查深度超限 |
| [函数、闭包与对象](04-functions-objects.md) | 传递函数、捕获变量、构造对象、使用继承和接口 |
| [模块与本地包](05-modules.md) | 组织多个文件、设置可见性、实现方法、声明本地依赖 |
| [注解与宏](06-metaprogramming.md) | 定义编译期常量，理解注解展开和函数级优化 |
| [实战教程](tutorial.md) | 读取 JSON 文件，校验成绩，计算平均值并验证错误路径 |

## 标准库与运行时

| 章节 | 内容 |
| --- | --- |
| [标准库入门](07-standard-library.md) | 模块索引、方法调用、错误状态与 `std.result` |
| [函数签名速查](api.md) | 按模块查询参数类型、重载和返回类型 |
| [字符串与 JSON](text.md) | Unicode 码点与字节、字符串处理、解析和构造 JSON |
| [列表、映射与集合](collections.md) | 选择容器，追加、查找、去重、复制和遍历 |
| [数学与测试](math-test.md) | 数值函数、浮点误差、断言和测试报告 |
| [文件与系统接口](platform.md) | 流、文件、路径、计时、随机数、进程和同步 TCP |
| [工作线程与异步 TCP](concurrency.md) | 原子整数、任务、Future、轮询、等待和取消 |
| [错误与资源](09-runtime.md) | 区分编译错误、运行时检查和可恢复的库错误，管理外部资源 |
| [编译期内存分析](11-memory.md) | 了解局部集合复用、逃逸、线程内存池和自动释放的范围 |

## 原生库、编译与排错

| 章节 | 内容 |
| --- | --- |
| [命令行参考](cli.md) | 输入输出、运行参数、目标平台、优化选项和退出状态 |
| [读懂编译错误](diagnostics.md) | 按诊断信息定位语法、类型、数组、闭包与原生符号问题 |
| [编译器与工具链](10-toolchain.md) | 代码生成、位码缓存、增量构建、失效条件与复测方法 |
| [目标平台与动态库](targets.md) | Linux、Windows、macOS、Wasm、导出函数、运行时与交叉编译 |
| [原生链接](native.md) | `std.native`、Linux 静态库与共享库、LLVM 位码、Windows x64 交叉链接 |
| [生成 C/C++ 绑定模块](native-bind.md) | 编写函数清单、检查头文件、选择重载、生成可导入的 Bid 模块 |
| [运行时动态加载](ffi.md) | 使用 `std.ffi` 打开 Linux 动态库，核对调用约定并关闭句柄 |
| [语法速查](grammar.md) | 对照简化 EBNF 检查声明、语句和表达式的结构 |

## 从仓库示例开始

完成构建后，可以直接复制命令运行。下表只列出部分输出，便于核对。

| 源文件 | 在仓库根目录执行 | 观察结果 |
| --- | --- | --- |
| [入门](../examples/hello.bid) | `./build/bid run examples/hello.bid` | `Hello, Bid!` |
| [数组快照](../examples/arrays.bid) | `./build/bid run examples/arrays.bid` | 总和从 17 变成 21 |
| [函数特化](../examples/functions.bid) | `./build/bid run examples/functions.bid` | 最后一行是 `42, 2.5, true` |
| [递归与递推](../examples/recursion.bid) | `./build/bid run examples/recursion.bid` | 循环和尾递归都得到第 10 项 55 |
| [闭包与引用](../examples/references.bid) | `./build/bid run examples/references.bid` | `2 passed, 0 failed` |
| [模块与跨文件实现](../examples/modules/main.bid) | `./build/bid run examples/modules` | `animal: Milo says hello!` |
| [线程和原子整数](../examples/workers.bid) | `./build/bid run examples/workers.bid` | `10 terms, total = 110` |
| [调用 C 函数](../examples/native/main.bid) | `./build/bid run examples/native --link examples/native/add.c` | `42` |

## 适用范围

- 语言手册描述当前编译器行为。对于可能变动的规则、已撤回的提案和未解决的问题，请查[语言设计记录](language-design.md)。
- Bid 不使用运行时 GC。编译器能自动回收部分局部集合和遍历快照。一些动态数据仍可能保留到线程结束。外部库需自行遵守签名和内存约定。
- 编译器运行在 Linux 上，可为 Linux、Windows、macOS 和 Wasm 生成产物。支持范围见[目标平台与动态库](targets.md)。TCP 示例需要允许本机网络通信的环境。
- 性能数据与测量条件见[原生程序对照](../benchmarks/native.md)、[原生库调用](../benchmarks/native_calls.md)和[增量构建](../benchmarks/incremental.md)。

返回[仓库说明](../README.md)。
