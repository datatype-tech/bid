# 值与类型

## 声明和赋值

用 `var` 声明一个名字并提供初始值。语言设计中把这样的声明称为“定义项”。编译器会推断其类型。同一个名字可以更新值，更新时要遵守原来的类型约束。例如 `var count = 10;` 创建整数，后续不能写 `count = "ten";`。

```bid
var main() => {
    var count = 10;
    var const step = 2;
    count += step;
    print("{num}\n", count);
}
```

程序输出 `12`。`const step = 2;` 是 `var const step = 2;` 的简写。两者都禁止对名字再次赋值，也都可以用运行时函数的返回值初始化。简写适用于根变量、局部变量、对象字段和循环变量。例如 `private const scale = 2;`、`for (const item in items)`。函数声明仍用 `var`。需要编译期求值时，使用 [define 宏](06-metaprogramming.md)。

## 标量类型

类型名称用于说明编译器推断的结果和诊断信息。声明字符串写 `var name = "Bid";`，直接写 `str name` 会报错。

| 类型 | 示例 | 说明 |
| --- | --- | --- |
| `num` | `42`、`-7`、`0x2A` | 有符号整数，整个程序统一使用 32 位或 64 位 |
| `double` | `0.5`、`2e3` | 64 位二进制浮点数 |
| `bool` | `true`、`false` | 条件和逻辑运算使用的布尔值 |
| `str` | `"你好"` | UTF-8 字符串 |
| `byte` | `byte(255)` | 0 到 255 之间的字节 |
| `char` | `char('🙂')` | Unicode 标量值 |
| `null` | `null` | 独立的空值类型，可与自身比较 |

若没有同名定义，`null` 表示空值。不能把它直接赋给字符串等其他类型。[JSON 模块](text.md)的 `json.null()` 返回 JSON 值。

### 数值运算与转换

两个整数相除向零截断。有一项为浮点数时，默认模式会把另一项的整数转换为 `double`。若要保留小数，先转换再做除法。

```bid
var main() => {
    var a = 7;
    var b = 2;
    print("{num} {double} {num}\n", a / b, double(a) / b, num(-3.75));
}
```

默认输出 `3 3.5 -3`。浮点数赋给整数前需要显式使用 `num(value)`。大整数转成 `double` 可能损失精度。固定 `--num32` 时需要手动统一类型，例如把例子中的浮点除法改成 `double(a) / double(b)`。自动扩宽、回绕与精度限制见[整数宽度与溢出](08-syntax.md)。

### 字节与字符

单引号字面量 `'🙂'` 的类型为 `num`，值是 128578。用 `char(n)` 将整数转换为字符。合法范围为 U+0000 到 U+10FFFF，排除 U+D800 到 U+DFFF。输出 `char(0)` 时会显示可见的 `\0`。

```bid
var main() => {
    var b = byte(65);
    var ch = char('🙂');
    print("{byte} {char} {num}\n", b, ch, num(ch));
}
```

输出为 `65 🙂 128578`。`num(b)` 和 `num(ch)` 可取回对应的整数。转换超出合法范围时，如果编译器能确定错误就会提前报错，其余情况在运行时检查。

## 字符串

字符串转换方法返回新值。需要保留结果时，把它赋给一个名字。用 `+` 连接字符串，`+=` 将连接结果赋回左侧。

```bid
var main() => {
    var text = "你好，Bid";
    var changed = text.replace("Bid", "世界");
    print("{str} / {str} / {num}\n", text, changed, changed.length());
}
```

输出为 `你好，Bid / 你好，世界 / 5`。`length()`、`slice`、`find` 以 Unicode 码点为单位。`text.echo()` 可直接输出字符串，不自动换行。详见[字符串与 JSON](text.md)。

## 定长数组

用非空字面量构造数组。元素必须有统一的标量类型。默认模式和 `--num64` 下，混合整数与浮点数的数组统一为浮点数组。长度是类型的一部分，所以不能把两个元素的数组赋给三个元素的数组。

```bid
var main() => {
    var const original = [2, 3, 5];
    var copy = original;
    copy[0] = 7;
    print("{num} {num} {num}\n", original[0], copy[0], copy.length());
}
```

输出为 `2 7 3`。下标从零开始，最后一个合法下标为 `copy.length() - 1`。常量数组不能直接写入元素，复制到可写变量后可以改副本。下标越界会触发[编译期或运行时检查](09-runtime.md)。需要变长序列时使用[标准库集合](07-standard-library.md)。

## 复制和共享

| 类型 | 赋值、传参和返回时的行为 |
| --- | --- |
| 标量、定长数组 | 复制值。修改副本不会改变原变量 |
| 普通对象 | 复制字段。字段自身遵守所属类型的复制规则 |
| 集合、任务等库句柄 | 复制句柄，共享底层资源 |
| 接口值和已绑定的实例方法 | 复制时共享接口存储或绑定的接收者副本 |

`const` 限制名字的重新赋值。对象的字段能否修改由字段自身的声明决定，集合也仍可调用 `push` 等方法。深层只读约束仍在讨论。详见[对象与闭包](04-functions-objects.md)和[编译期内存分析](11-memory.md)。
