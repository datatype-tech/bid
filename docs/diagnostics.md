# 读懂编译错误

先用 `bid check` 区分语法和类型错误，再用 `bid run` 复现与数据有关的问题。涉及多个文件时，先读错误所在的源码位置，再沿导入链回到入口。命令行参数、链接器和缓存问题另见[命令行参考](cli.md)。

## 跟着诊断找到位置

在 Linux 终端运行下面的命令。这个程序有意把字符串赋给整数，用于观察错误，预期退出状态为 1。

```sh
bid check - <<'BID'
var main() => {
    var n = 1;
    n = "2";
}
BID
```

编译器会向标准错误输出以下内容。

```text
<stdin>:3:7: error: cannot assign str to num
  |     n = "2";
  |       ^
```

`<stdin>` 表示从标准输入读入。第 3 行第 7 个字节是赋值符号。编译器从初值 `1` 推断出 `n` 的类型是 `num`，而 `"2"` 的类型是 `str`。要进行数值计算就写 `n = 2;`。如果要保留前导零等文本信息，可以从一开始就使用字符串，例如 `var n = "01";`。

## 根据错误信息查找原因

以下均为诊断中可搜索的片段。名字、下标和具体类型会随代码变化。

| 诊断片段 | 触发方式 | 修改建议 |
| --- | --- | --- |
| `expected ';', found '}'` | 语句未结束就关闭了代码块 | 检查右花括号前一条语句。对照[语句边界](grammar.md) |
| `cannot assign to const` | 改写只读名字，或在闭包内改写按值捕获的变量 | 确认是否需要修改原值。共享可写变量时可用[引用捕获](04-functions-objects.md) |
| `cannot assign double to num` | 整数变量接收到浮点值 | 需要保留小数时以浮点值初始化，需要截断时显式调用 `num(x)` |
| `if requires a bool condition` | 将整数当作布尔值，例如 `if (n)` | 明确比较条件，例如 `if (n != 0)` |
| `cannot infer the element type of an empty array` | 使用了 `[]` | 固定长度时提供元素。需要逐项追加时使用[列表](collections.md) |
| `array index out of bounds` | 负下标或下标达到数组长度 | 使用 `0 <= i && i < xs.length()`，或改用 `for (var x in xs)` |
| `format placeholder 'str' does not match num` | 给 `{str}` 传了整数 | 使用 `{num}`，并检查每个占位符与参数的顺序 |
| `expects 2 arguments, got 1` | 调用时少传实参 | 检查函数声明。标准库可以查[签名速查表](api.md) |
| `not all paths return a value` | 只有条件成立时才返回结果 | 补上条件不成立时的返回路径 |
| `cannot infer recursive return type` | 编译器无法从递归环中确定返回类型 | 在递归之前写一条有明确返回值的终止分支，见[递归与递推](recursion.md) |
| `@tailrec requires a direct self call in return position` | 自调用后还要执行计算，或通过别名调用 | 把中间结果作为参数传递，直接返回对自身的调用 |
| `@tailrec cannot change parameter types` | 下一轮传入的实参类型与本轮形参不同 | 检查初值与递推表达式的类型，尤其是 `0` 和 `0.0` |
| `semantic analysis too deeply nested` | 多个函数叠加了过深的表达式或语句 | 把长链拆为中间变量，减少嵌套层数 |
| `cannot assign a different callable` | 用另一处定义的 Lambda 覆盖原函数值 | 需要运行时切换实现时，用带 `call` 方法的[接口](04-functions-objects.md) |
| `worker cannot access global` | 工作线程或它调用的辅助函数直接访问根变量 | 在父线程创建闭包并按值捕获允许的类型，见[工作线程](concurrency.md) |
| `conflicting native signature` | 同一原生符号使用了不一致的类型声明 | 对照头文件合并声明，使用[绑定生成器](native-bind.md)核对参数和返回值 |

## 为什么检查通过，运行时还是失败

### 可变数据需要运行时检查

`bid eval '1 / 0'` 的除数是常量，编译器会直接拒绝。下面的程序使用可变局部变量。用 `check` 检查会通过，但执行时会打印 `bid: integer division by zero` 并返回 1。

```sh
printf '%s\n' 'var main() => { var n = 0; print(42 / n); }' | bid check -
printf '%s\n' 'var main() => { var n = 0; print(42 / n); }' | bid run -
```

做除法之前应明确处理零值。下面的程序约定没有样本时打印提示，有样本时计算平均值。

```bid
var show_average(total, count) => {
    if (count == 0) {
        print("no samples\n");
        return;
    }
    print("{double}\n", double(total) / double(count));
}

var main() => {
    show_average(0, 0);
    show_average(7, 2);
}
```

预期输出如下。

```text
no samples
3.5
```

### 动态列表的越界要检查库错误

定长数组越界可能终止程序。动态列表的 `get` 越界时会返回占位值并设置库错误。要分清合法的零与失败，应先保存 `var item = std.result(xs.get(i));`，再检查 `item.ok`。参见[完整示例](07-standard-library.md)。

### 程序可以主动返回非零值

`bid run examples/constructor.bid` 的退出状态为 `42`。这个[构造函数示例](../examples/constructor.bid)把计算结果作为入口返回值，不会自动把它打印到终端。若希望把结果显示给用户，使用 `print` 输出，再从 `main` 返回表示成功的 `0`。
