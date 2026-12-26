# 注解与宏

以下语法可用于 0.5.0。自定义注解的调用时机、叠加顺序、函数级优化策略与宏的作用域是当前版本采用的暂定规则。

## 自定义注解

使用内置 `@annotation` 注册注解。处理函数至少需要一个参数，最后一个参数接收被标注函数的可调用函数体。无参数的注解可以省略括号。完整示例见 [annotations.bid](../examples/annotations.bid)。

```bid
@annotation
var log(message, action) => {
    print("{str} ", message);
    action("Bid");
}

@log("start")
var greet(name) => {
    print("hello, {str}\n", name);
}

var main() => greet("world");
```

程序输出 `start hello, Bid`。保留上面的 `log` 和 `main`，去掉 `@log("start")`，把 `greet` 替换为下面的函数，就能看到编译器展开后的等价调用。

```bid
var greet(name) => log("start", (name) => {
    print("hello, {str}\n", name);
});
```

- 声明本身不执行注解。每次调用 `greet` 时，编译器生成的调用按顺序传入注解实参，并将原函数体封装成 Lambda 放在最后。
- 处理函数决定是否调用、调用几次以及传入什么参数。示例由 `log` 选择字符串 `"Bid"`。如果希望转发调用者的 `name`，可以写 `@forward(name)`，并在处理函数中使用 `action(name)`。
- 处理函数可以无返回值，也可以返回普通值。该结果就是被标注函数的调用结果。处理函数无需返回函数。
- 多层注解从上往下进入。上方处理函数调用 `action` 时会进入下一层。外层没有调用 `action` 时，内层和原函数体都不会执行。
- 可以在模块根作用域或对象的静态方法上注册注解。使用时写点分路径，如 `@Tools.Hooks.twice`、`@helpers.log`。普通静态调用仍写作 `Tools.Hooks::twice(...)`。实现体中的闭包使用[按值捕获规则](04-functions-objects.md)。

### 叠加注解并转发参数

下面的 `trace` 在被标注函数执行前后各输出一行，并把实参 `x` 原样交给下一层。

```bid
@annotation
var trace(label, value, action) => {
    print("enter {str}\n", label);
    var result = action(value);
    print("leave {str}\n", label);
    return result;
}

@trace("outer", x)
@trace("inner", x)
var twice(x) => x * 2;

var main() => print(twice(21));
```

输出顺序如下。

```text
enter outer
enter inner
leave inner
leave outer
42
```

## 编译器注解

### 声明调用频率与内联偏好

可以在函数或方法声明前添加下列标记。每种标记最多写一次。空括号可以省略，例如 `@hot` 与 `@hot()` 等价。标记只影响编译过程，无需引入模块，也不会在调用时执行额外的处理函数。

| 标记 | 适用场景 | LLVM 属性 |
| --- | --- | --- |
| `@inline` | 函数很短，希望编译器考虑把函数体展开到调用处 | `inlinehint` |
| `@noInline` | 避免将大段代码复制到多个调用点 | `noinline` |
| `@hot` | 经测量，函数在常用路径上频繁执行 | `hot` |
| `@cold` | 很少进入的错误报告或清理路径 | `cold` |

```bid
@inline
@hot
var next(x) => x + 1;

@cold
@noInline
var report(n) => print("unexpected value {num}\n", n);

var main() => {
    var n = next(41);
    if (n != 42) {
        report(n);
        return 1;
    }
    print(n);
    return 0;
}
```

程序输出 `42`。保存为 `hints.bid`，用 `bid ir -O0 hints.bid` 可看到 `hot inlinehint` 和 `cold noinline`。再用 `bid ir -O2 hints.bid` 比较。优化器可能直接算出结果并删除不会执行的分支，标记了 `@noInline` 的函数也可能随之消失。

- `@inline` 是建议。是否展开取决于优化等级、函数体和调用位置。该标记无法保证递归调用不耗费栈空间。直接返回自身调用时，可用 [`@tailrec` 检查尾递归](recursion.md)，包括条件表达式中直接返回自身调用的分支。
- `@hot` 与 `@cold` 互斥，`@inline` 与 `@noInline` 互斥。显式指定 `@noOptimize` 或 `@optimize("O0")` 时也不能写 `@inline`。命令行的 `-O0` 仍可用于调试含 `@inline` 的程序。
- 同一声明的各个类型特化都继承标记。与自定义注解叠加时，标记作用于对外调用的函数，处理函数和原函数体生成的 Lambda 各自编译。对象或接口声明本身不可加这些标记。
- 这些名字在无前缀的注解位置由编译器识别。若原有自定义注解同名，可用模块限定名，例如 `@helpers.hot`。

### 指定优化等级

```bid
@noOptimize
var inspect(value) => {
    var result = value + 0;
    return result;
}

@optimize("O2")
var calculate(value) => value * 2;

var main() => print(inspect(calculate(21)));
```

该程序输出 `42`。支持 `@optimize("O0")`、`"O1"`、`"O2"`、`"O3"`、`"Os"`、`"Oz"`。同一函数只能声明一个优化策略。`@noOptimize` 等价于 `@optimize("O0")`。非法等级、重复声明或多余的参数会在编译时报告。

- 没有注解的函数跟随命令行等级。指定不同等级时，编译器按等级分组运行 LLVM 函数级优化。具体流水线见 [backend.c](../src/backend.c)。
- `O0` 设置 `noinline`、`optnone`。`Os` 设置 `optsize`，`Oz` 进一步设置 `minsize`。可以通过 `bid ir --no-cache 文件.bid` 查看。
- 函数级策略作用于 IR 优化。模块分析、必要的转换和目标机器代码生成仍受整个程序及全局等级影响。无法保证单个函数的机器码和单独以相同等级构建的程序完全相同。

## 编译期常量宏

```bid
define("BASE", 6 * 7);
define("FORMAT", "answer = {num}\n");

var main() => {
    define("ANSWER", true ? BASE : 1 / 0);
    print(FORMAT, ANSWER);
}
```

上例输出 `answer = 42`。未选中的 `1 / 0` 会进行类型检查，但不会求值。`define` 采用函数式写法，在编译时求值并在使用处替换为字面量。宏本身不占运行时存储。名称必须是有效的非关键字标识符字符串。值支持标量字面量、先前的宏、括号、一元及二元运算和三元表达式。逻辑运算和条件表达式遵守短路规则。所有分支都须为常量表达式。实际求值的除零和整数除法溢出在编译时报告。

宏可以位于模块根、函数体或内层代码块中，从定义位置起可见。同一作用域禁止重名，内层允许遮蔽。模块根宏可以通过导入别名访问，例如 `config.LIMIT`。整数宏可以用作 `switch` 标签，字符串宏可以用作格式串。`import` 的路径仍须直接写字符串字面量。

`var const` 仍用于只读定义项，可以由运行时表达式初始化。当前 `define` 不接受运行时值、函数调用或带参数的宏。

### 怎样选择

| 需求 | 建议 |
| --- | --- |
| 在多个 `case` 中使用可读的整数名称 | 用 `define` 声明编译期常量 |
| 把运行时获取的结果保存在只读变量中 | 用 `var const`，后续不能重新赋值 |
| 参数化计算并复用逻辑 | 用普通[函数](04-functions-objects.md) |
| 对多处调用添加相同的前后处理 | 用 `@annotation` 注册处理函数 |

## 接口标记

0.5.0 增加无参数的内置标记 `@interface`。编译器据此检查成员签名并生成[接口派发](04-functions-objects.md)。标记本身不会在运行时调用处理函数。
