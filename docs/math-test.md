# 数学函数与测试

本页说明 `std.math` 的数值规则和 `std.test` 的测试报告。以下示例可以分别保存为 `main.bid`，用 `bid run main.bid` 执行。

## std.math

用 `var math = import("std.math");` 导入。圆周率可以写成 `math.pi` 或 `math.PI`，自然对数的底可以写成 `math.e` 或 `math.E`。四个名字都表示编译期的 `double` 值。

```bid
var math = import("std.math");

var main() => {
    var x = 3;
    var y = 4;
    var distance = math.sqrt(x * x + y * y);
    print("{double}\n", distance);
    print("{double} {double} {double} {double}\n",
          math.floor(-2.5), math.ceil(-2.5), math.trunc(-2.5), math.round(-2.5));
}
```

```text
5
-3 -2 -2 -3
```

| 调用 | 结果 |
| --- | --- |
| `abs(x)` | 绝对值。整数输入返回 `num`，浮点输入返回 `double` |
| `min(x, y)`、`max(x, y)` | 取较小值或较大值。两个整数返回 `num`，有浮点参数时返回 `double` |
| `floor(x)`、`ceil(x)` | 分别向负无穷和正无穷方向取整 |
| `trunc(x)`、`round(x)` | 分别向零取整和取最接近的整数。`round` 遇到半整数时向远离零的方向取整 |
| `sqrt(x)`、`pow(x, y)` | 平方根和 x 的 y 次幂 |
| `sin(x)`、`cos(x)`、`tan(x)` | 正弦、余弦、正切。角度用弧度表示 |
| `log(x)`、`exp(x)` | 自然对数和以 e 为底的指数 |
| `finite(x)` | 有限数返回 `true`，无穷或 NaN 返回 `false` |

从 `floor` 到 `exp` 的函数都接受整数或浮点参数并返回 `double`，即使计算结果恰好是整数。若需要整数，可在检查范围后显式调用 `num(value)`。大整数转为 `double` 时可能丢失精度，详见[数值规则](08-syntax.md)。

### 非有限结果与整数边界

返回 `double` 的函数如果得到非有限结果，会保留该结果并设置错误。当前整数宽度下的最小有符号整数没有可表示的正绝对值，对它调用 `abs` 会返回 0 并设置错误。用 [std.result](07-standard-library.md) 保存数值和错误状态。

```bid
var std = import("std");

var main() => {
    var r = std.result(std.math.sqrt(-1));
    print("{bool} {bool}\n", r.ok, std.math.finite(r.value));
    if (!r.ok) print("{str}\n", r.error);
}
```

```text
false false
math domain or range error
```

`finite` 只检测传入的数值。它和整数版 `min`、`max` 都不会主动清空前一次错误。检验浮点计算是否接近预期时，应根据量级选择容差，下面的正弦测试用绝对误差作判断。

## std.test

```bid
var math = import("std.math");
var test = import("std.test");

var main() => {
    var limit = 1e-12;
    test.assert(math.min(7, 3) == 3, "integer minimum");
    test.register("sine of pi", () => math.abs(math.sin(math.pi)) < limit);
    test.register("negative half", () => math.round(-2.5) == -3.0);
    return test.report();
}
```

程序输出 `3 passed, 0 failed`，退出状态为 0。

| 调用 | 执行时机与结果 |
| --- | --- |
| `test.assert(condition, name)` | 当场记录一个布尔结果。失败时向标准错误写入 `FAIL` 和名称，继续执行，无返回值 |
| `test.register(name, callback)` | 按调用顺序登记测试。回调必须无参数且返回 `bool`，登记操作无返回值 |
| `test.report()`、`test.run()` | 依次执行已登记的测试，向标准输出打印累计通过数和失败数。全部通过返回 0，有失败返回 1 |

在 `main` 中返回报告值，命令行才能通过退出状态判断测试成败。可将第一条断言的预期值改为 `4`，此时标准错误包含 `FAIL integer minimum`，标准输出为 `2 passed, 1 failed`，退出状态为 1。

每次报告会取出当前待执行的回调，再次报告不会重复运行这批回调，但已记录的计数会保留。如果在回调内登记其他测试，新测试留到下一次报告执行。

如果回调内又调用 `test.report()` 或 `test.run()`，会同步执行新登记的测试。内层报告先打印，外层要等回调返回后才记录该回调的结果。两种调用合计最多能嵌套 64 层，包括最外层。尝试进入第 65 层时程序向标准错误写入 `bid: test report nesting limit exceeded` 并以状态 1 退出。前一次报告已返回后再调用，不会叠加深度。

建议把报告调用放在 `main` 末尾，避免在测试回调内重复登记并执行自身。断言失败会被计入报告，导致整个程序退出的[运行时错误](09-runtime.md)无法由报告函数捕获。

更多边界用例见[数学测试](../tests/math.bid)。实现见[数学函数](../runtime/math.c)和[测试报告](../runtime/test.c)。
