# 标准库

用 `var std = import("std");` 导入标准库，便可写 `std.math.sqrt(9)`。也可以只导入一个模块，例如 `var math = import("std.math");`，随后写 `math.sqrt(9)`。两种写法都在编译时检查函数名、参数个数和参数类型。

## 模块索引

需要核对参数顺序、类型或返回值时，可查阅[标准库函数签名速查](api.md)。

| 想做的事 | 模块 | 常用入口 |
| --- | --- | --- |
| 打印、读一行、操作文件流 | [std.io](platform.md) | [`printf` 和 `print`](05-modules.md)、`read_line`、`open` |
| 查找和替换文本 | [std.string](text.md) | `slice`、`find`、`replace` |
| 解析或构造 JSON | [std.json](text.md) | `parse`、`object`、`encode` |
| 收集元素、按键查找、去重 | [std.collections](collections.md) | `numbers`、`map`、`set` |
| 求平方根、取整、计算三角函数 | [std.math](math-test.md) | `sqrt`、`round`、`sin` |
| 编写断言和注册测试 | [std.test](math-test.md) | `assert`、`register`、`report` |
| 读写文件、处理路径 | [std.fs、std.path](platform.md) | `read`、`write`、`join` |
| 计时或获取随机数 | [std.time、std.random](platform.md) | `monotonic`、`elapsed`、`range` |
| 读取启动参数或运行子进程 | [std.process](platform.md) | `args`、`env`、`run` |
| 通过 TCP 传输文本 | [std.net](platform.md) | `listen`、`connect`、[异步收发](concurrency.md) |
| 并行计算并安全累加结果 | [std.thread、std.atomic](concurrency.md) | `spawn`、`join`、`add` |
| 编译时链接 C 或 C++ 函数 | [std.native](native.md) | `call`、[生成 Bid 模块](native-bind.md) |
| 程序运行时选择 Linux 动态库 | [std.ffi](ffi.md) | `open`、`has`、`close` |

`print(...)` 是 `std.io.printf(...)` 的简写，可直接使用。多种值支持方法调用。例如 `xs.get(0)` 和 `std.collections.get(xs, 0)` 等价。方法名相同不代表结果相同，`text.length()` 返回码点数，`xs.length()` 返回元素数。

## 保存一次调用的结果

从列表取值时，`0` 既可能是正常数据，也可能是越界后的返回值。用 `std.result` 可以区分这两种情况。

```bid
var std = import("std");

var main() => {
    var xs = std.collections.numbers();
    xs.push(0);
    var missing = std.result(xs.get(1));
    var found = std.result(xs.get(0));

    print("{bool} {num}\n", missing.ok, missing.value);
    print("{bool} {num}\n", found.ok, found.value);
    if (!missing.ok) print("{str}\n", missing.error);
}
```

输出如下。

```text
false 0
true 0
collection index out of bounds
```

`std.result(expr)` 先清空当前线程的错误状态，求值一次，然后保存三个只读字段。

| 字段 | 内容 |
| --- | --- |
| `.value` | 表达式的值，保留推断出的类型 |
| `.ok` | 求值结束时是否没有库错误 |
| `.error` | 错误说明，成功时为 `""` |

只读字段保存原值。若值是集合或文件流，复制句柄后仍然指向同一资源。需要独立集合时使用 [snapshot()](collections.md)。

## 立即检查错误

只关心当前操作时，直接在调用后检查 `std.ok()`，失败时用 `std.error()` 读取原因。`std.clear_error()` 显式清空错误。错误状态按线程独立保存。并非每次调用都会重置错误，例如列表的 `length()` 不会清空前一次越界错误。

一个表达式中连续调用多个库函数，后一次操作可能覆盖前一次的错误。例如 `std.result(xs.get(1) + xs.get(0))` 的最后一次读取成功时，第一次越界信息会丢失。处理不可信输入时，应逐步保存并检查每一步的结果。

`std.result` 只接受有返回值的表达式。它不能拦截导致程序退出的[运行时错误](09-runtime.md)，也不会自动把外部 C 函数返回的状态码翻译为 Bid 错误。

本手册记录 0.5.0 的实现。平台接口按 Linux 环境说明，各目标的运行时支持范围见[目标平台与动态库](targets.md)。
