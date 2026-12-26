# 作用域与控制流

## 程序入口与作用域

程序从无参数的 `main` 开始执行函数体。在此之前，编译器安排依赖模块先初始化，每个文件的根定义项按声明顺序初始化一次。循环导入会报错。用 `bid deps` 查看[模块顺序](05-modules.md)。

在文件顶层可以使用 `var`、`const`、`define` 和 `implement`，也可以给函数加注解。根变量和对象字段的初始化表达式可以调用函数。独立的输出、循环等语句要放进函数。

```bid
var label = "root";

var main() => {
    var label = "outer";
    {
        var label = "inner";
        print("{str} ", label);
    }
    print("{str}\n", label);
}
```

输出为 `inner outer`。内层同名声明会遮蔽外层名字。离开代码块后，外层声明重新可见。同一作用域内不能重复声明同名变量。

`main` 不能当作普通函数调用或保存为函数值。它可以返回一个整数作为退出状态，不返回值时成功状态为 0。命令行参数通过 [std.process](platform.md) 获取。

## 条件分支

`if` 和循环条件要求 `bool`，整数要显式比较，例如写 `n != 0`。省略花括号时只有紧随其后的一条语句受控制，缩进不改变语义。

```bid
var classify(n) => {
    if (n < 0) return "negative";
    if (n == 0) {
        return "zero";
    } else {
        return "positive";
    }
}

var main() => print(classify(3));
```

程序输出 `positive`。多个分支都返回值时，返回类型须一致。需要在两个值中选择时，也可以用条件表达式。

### 条件表达式与短路

`condition ? yes : no` 只求值选中的分支，编译器对两边都做类型检查。通常两边类型需要一致。默认模式和 `--num64` 允许在整数与浮点数之间选择，结果统一为 `double`。连续的条件表达式按右结合解析，优先级见[运算符](08-syntax.md)。

```bid
var main() => {
    var n = 0;
    var value = n == 0 ? 0 : 100 / n;
    var large = n != 0 && 100 / n > 10;
    print("{num} {bool}\n", value, large);
}
```

输出为 `0 false`。两个除法都不会执行。`&&` 在左侧为假时跳过右侧，`||` 在左侧为真时跳过右侧。

### 在跳转语句后写条件

`return value if condition;` 等价于 `if (condition) return value;`。先判断条件，只有条件为真时才计算返回值。条件必须是 `bool`。同样的写法适用于 `return if condition;`、`break if condition;` 和 `continue if condition;`。

```bid
var total_before_stop(xs) => {
    var sum = 0;
    for (const x in xs) {
        continue if x < 0;
        break if x == 0;
        sum += x;
    }
    return sum;
}

var main() => {
    const total = total_before_stop([2, -1, 3, 0, 9]);
    return 1 if total != 5;
    print(total);
    return 0;
}
```

程序跳过负数，在第一个 0 处停止，输出 `5`。条件后置只用于这三种跳转语句。普通表达式和带 `else` 的分支继续写成前置 `if`。一个返回值函数只写一条有条件的 `return`，仍需要处理条件不成立的路径。

## 循环

| 写法 | 何时检查条件或取值 |
| --- | --- |
| `while (condition) { ... }` | 每轮开始前检查，可以一次也不执行 |
| `do { ... } while (condition);` | 先执行一次，再在每轮末尾检查 |
| `for (var i = 0; i < n; i++) { ... }` | 初始化一次，每轮先检查条件，循环体执行完再执行步进表达式 |
| `for (!n) { ... }` | 进入循环时求值一次，执行给定次数 |
| `for (i in a..b) { ... }` | 从 `a` 递增到 `b` 之前，不含 `b` |
| `for (i in a..=b) { ... }` | 从 `a` 递增到 `b`，包含 `b` |
| `for (item in items) { ... }` | 进入循环时保存数组或集合的快照，逐项取出 |

在这些 `in` 循环里，`for (i in ...)` 是 `for (var i in ...)` 的简写。两种写法都会声明一个局部变量，循环外同名的变量保持原值。希望禁止给循环变量赋值时，写成 `for (const i in ...)` 或 `for (var const i in ...)`。

### 计数与跳转

`continue` 结束当前轮。在三段式 `for` 中，执行步进表达式后再检查条件。`break` 跳出最近的循环或 `switch`。在没有目标的位置使用这两个语句会报错。

```bid
var main() => {
    for (var i = 0; i < 10; i++) {
        if (i == 3) continue;
        if (i == 8) break;
        print(i);
    }
    print("\n");
}
```

程序输出 `0124567`。

### 重复指定次数

`for (!n)` 中的 `!` 标记次数循环。`n` 必须是非负整数，零次直接跳过。能确定的负次数在编译时被拒绝，动态负次数触发运行时错误。进入循环后修改原变量不改变总次数。

```bid
var main() => {
    var n = 3;
    for (!n) {
        n = 0;
        print("x");
    }
}
```

程序输出 `xxx`。

### 整数区间与递推

`0..3` 依次给出 0、1、2，适合按下标访问数组。`1..=3` 依次给出 1、2、3，适合按自然数编号。下面从第 0 项和第 1 项开始，每次把相邻两项的和作为下一项。

```bid
var main() => {
    var previous = 0;
    var current = 1;
    for (i in 2..=10) {
        var next = previous + current;
        previous = current;
        current = next;
        if (i == 10) print("F({num}) = {num}\n", i, current);
    }
}
```

输出为 `F(10) = 55`。递推只保留相邻两项和一个临时值，无需保存整个数列。计算更大项时要留意[整数宽度和溢出](08-syntax.md)。例如第 47 项已超过有符号 32 位整数的最大值，可以用 `--num64` 计算。

- 两个端点都必须是 `num`。先计算起点，再计算终点，各计算一次。即使区间为空也会计算两端。端点表达式中的同名变量指向循环外的绑定。
- 每轮递增 1。起点大于终点时两种区间都为空。端点相等时，`a..a` 为空，`a..=a` 只执行一轮。闭区间可以安全地在当前整数宽度的最大值结束。
- 循环变量保存本轮的值。修改它只影响本轮，`continue` 会进入下一轮。需要倒序、指定步长或每轮重新计算上界时，使用三段式 `for`。
- `..` 和 `..=` 只用于 `in` 循环头。编译器直接生成整数比较和递增，不会分配区间数组。

### 按快照遍历

```bid
var main() => {
    var xs = [1, 2, 3];
    for (var item in xs) {
        xs[2] = 9;
        print(item);
    }
    print(" / {num}\n", xs[2]);
}
```

输出为 `123 / 9`。循环仍会读到原来的 3。修改循环变量本身也不会回写数组。动态序列遵循相同的快照规则，映射和集合按插入顺序遍历键。只读循环变量可写成 `for (var const item in xs)`。见[数组示例](../examples/arrays.bid)。

## switch 多分支选择

`switch` 接受整数。`case` 使用整数或字符字面量，也可以使用展开为整数的 `define` 宏。允许负整数。标签值不能重复，最多有一个 `default`。

```bid
var main() => {
    var count = 2;
    switch (count) {
        case 1:
        case 2:
            print("small");
            break;
        default:
            print("other");
    }
}
```

输出为 `small`。匹配一个标签后，控制流会继续进入后续标签，直到遇到 `break`、`return` 或分支结构结束。每个标签的局部变量只在当前标签范围内可见。如果 `switch` 位于循环内，`continue` 会跳到最近一层循环的下一轮。见[分支测试](../tests/switch.bid)。
