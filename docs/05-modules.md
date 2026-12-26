# 模块与跨文件实现

一个源文件是一个模块。导入其他文件时使用点分路径，例如 `import("models.animal")`。多个模块可放在同一个包中。同一目录中的多个模块不需要 `bid.mod`。0.5.0 已实现的清单格式、精确版本和可见性规则仍可能在以后调整。

## 最小双文件项目

把以下两个文件放在同一个目录里。先写工具模块 `arithmetic.bid`，其中 `factor` 只在本文件内可见。

```bid
private var const factor = 2;
export var twice(x) => x * factor;
```

再写入口 `main.bid`。导入时不带扩展名。

```bid
var arithmetic = import("arithmetic");

var main() => print(arithmetic.twice(21));
```

进入该目录，运行 `bid deps` 可以看到 `arithmetic.bid` 排在 `main.bid` 前面。运行 `bid run` 打印 `42`。如果改为直接访问 `arithmetic.factor`，编译器会报告该名字为私有成员。

## 拆分声明与实现

在仓库根目录执行以下命令，第三条会打印 `animal: Milo says hello!` 并换行。

```sh
./build/bid deps examples/modules
./build/bid check examples/modules
./build/bid run examples/modules
```

[models/animal.bid](../examples/modules/models/animal.bid) 声明对象。方法只写签名时，在参数列表后加分号。构造函数也可以这样声明。

```bid
var Animal() => {
    var name = "";
    var init(name);
    var speak();
    var static category();
}
```

[animal_impl.bid](../examples/modules/animal_impl.bid) 导入声明所在的模块，再用根作用域的 `implement` 补全成员。实例方法与构造函数用 `.`，静态方法前用 `::`。

```bid
var model = import("models.animal");
var io = import("std.io");

implement model.Animal.init(label) => {
    this.name = label;
}

implement model.Animal.speak() => {
    io.printf("{str} says hello!\n", name);
}

implement model.Animal::category() => "animal";
```

[main.bid](../examples/modules/main.bid) 把声明和实现都纳入依赖。这里 `methods` 只用于引入实现，调用仍通过类型或实例进行。

```bid
var model = import("models.animal");
var methods = import("animal_impl");

var main() => {
    var pet = model.Animal("Milo");
    print("{str}: ", model.Animal::category());
    pet.speak();
}
```

可以把前面三个代码块分别保存为 `models/animal.bid`、`animal_impl.bid`、`main.bid`。`models` 目录与后两个文件位于同一层。若删除入口对 `animal_impl` 的导入，编译器在构造 `Animal` 时找不到 `init` 的实现，即使实现文件还在磁盘上也会报错。

## 路径、作用域和初始化

- 一个 `.bid` 文件对应一个模块。`import` 接受一个字符串字面量，每段名称以 ASCII 字母或下划线开头，后续允许数字。点分名称 `models.animal` 映射为 `models/animal.bid`。不接受斜线、空段或上级路径。
- 同一包内的文件共用一个模块根。项目根默认为入口所在目录。标准输入和 `eval` 默认从当前目录查找。`--root 目录` 可以覆盖默认值。比如 `bid check --lib --root examples/modules examples/modules/animal_impl.bid`。
- 编译器从入口沿所有显式导入查找依赖，包括函数体中的导入。实现文件可以由入口直接导入，也可以经由其他模块间接导入。目录中未被引用的文件不会自动加入。
- 不同文件有独立的根作用域，可以定义同名函数。项目模块的根定义项默认公开。可以写 `var m = import("math");` 再调用 `m.add(2, 3)`，也可以直接写 `import("math").add(2, 3)`。模块别名不能重新赋值。多个别名读写同一模块的可变根定义项时共享状态，`var const` 仍受保护。
- 依赖先于导入方初始化，同一模块内的根定义项按源码顺序初始化。同一文件只初始化一次，循环导入会在形成环的导入位置报错。当前导入栈最多容纳 128 个文件。被导入的模块不能声明 `main`。
- `bid deps` 按上述顺序列出源文件，每个文件一行，入口在最后。该命令解析语法和导入关系。使用 `bid check` 进行完整的程序语义检查，或用 `bid check --lib` 检查没有入口的模块。

## 声明与实现的检查

1. 空声明仅限对象成员。`implement` 的路径依次是项目模块别名、一层或多层对象名和已声明的成员名，如 `implement model.Widgets.Button.init(x) => { this.n = x; }`。实现必须匹配成员种类与参数数量，参数名允许改变。已有函数体的成员不能再次实现。
2. 实例方法使用声明对象的字段，`this.name` 可以明确指定字段。实现中可见的模块级定义项和导入来自实现文件。实现可以写在导入之前。绑定导入别名后，后续根初始化即可调用本文件补全的方法，见[初始化测试](../tests/root_calls/main.bid)。例子里的 `name` 来自 `Animal`，`io` 来自 `animal_impl.bid`。
3. 程序从根初始化和 `main` 沿调用关系推断类型。调用到尚未实现的成员时，会在调用点报告完整成员名和声明文件。没有调用的成员可以暂时保留空声明。已加载的重复实现、未知成员和签名不匹配总会报错。
4. 编译器也会检查未调用的函数体。依赖实参才能确定的类型检查延迟到实际调用。只有从初始化或入口可达的函数特化会进入 LLVM IR。

## 标准库和输出

`std` 和 `std.*` 保留给标准库。可用模块见[标准库](07-standard-library.md)。导入时如果对应位置存在同名项目文件，编译器会报告冲突。`import("std.io")` 只能访问该层成员，不能沿别名返回上级或访问同级模块。

下面四次调用各打印一行相同的文字。

```bid
var std = import("std");

var main() => {
    var name = "Bid";
    std.io.printf("hello, {str}\n", name);
    import("std").io.printf("hello, {str}\n", name);
    import("std.io").printf("hello, {str}\n", name);
    print("hello, {str}\n", name);
}
```

`print` 是 `import("std.io").printf` 的语法糖。字面量格式串支持 `{str}`、`{num}`、`{double}`、`{bool}`、`{byte}`、`{char}` 和 `{null}`。默认模式和 `--num64` 下 `{num}` 也接受浮点值。编译时检查占位符、数量和类型。`{{` 和 `}}` 各表示一个花括号，百分号按原文输出。也可以只传一个标量值。输出不自动换行。

## 可见性

根声明和对象成员默认公开。在声明前加 `export` 显式公开，或加 `private` 将名字限定在声明所在文件。两个前缀放在 `var`、`define` 或注解列表之前。它们是上下文关键字，仍然可以写 `var private = 1;`。局部定义项不能指定可见性。

在 `meter.bid` 中，可以隐藏初始值和可变字段。

```bid
private define("START", 41);
export var Meter() => {
    private var value = START;
    export var next() => {
        value++;
        return value;
    }
}
```

在入口文件中，`import("meter").Meter().next()` 返回 42。跨文件访问 `START`、直接读写 `value`、在其他文件的派生对象中引用 `value` 均会报错。跨文件 `implement` 的实现体也遵循所在文件的访问权限。公开函数仍能返回内部计算出的值。要避免将依赖模块的别名公开，可写 `private var helper = import("helper");`。

## 本地包和版本

项目可以在模块根放置 UTF-8 文本清单 `bid.mod`。例如，下列目录中有一个应用、一个相邻的工具包和一个按版本存放的依赖。

```text
workspace/
    app/
        main.bid
        bid.mod
        bid_packages/base/1.0.0/
            bid.mod
            lib.bid
    tools/
        bid.mod
        lib.bid
        math.bid
```

`app/bid.mod` 指定相对于本清单的本地目录。

```text
package app 0.1.0
require tools 1.2.3 ../tools
```

`tools/bid.mod` 省略依赖路径时，使用项目根下的 `bid_packages/包名/版本/`。在此例中，`app/bid_packages/base/1.0.0/bid.mod` 需包含 `package base 1.0.0`。

```text
package tools 1.2.3
require base 1.0.0
```

下面四个文件组成一个可运行的项目。进入 `app` 执行 `bid run` 会输出 `42`。

```bid
// app/bid_packages/base/1.0.0/lib.bid
export define("INC", 2);
```

```bid
// tools/math.bid
export var twice(x) => x * 2;
```

```bid
// tools/lib.bid
private var base = import("base");
private var math = import("math");
export var answer(x) => math.twice(x) + base.INC;
```

```bid
// app/main.bid
var tools = import("tools");
var main() => print(tools.answer(20));
```

- 包名为合法标识符，`std` 保留。项目清单可省略 `package` 行，作为依赖使用的包必须在第一条指令声明名称和版本。可用空行和以 `#` 开头的整行注释。路径占据版本号后该行剩余的文字，可包含空格，无需引号。
- 版本须为三段十进制整数，各段除 `0` 外无前导零。只支持精确版本，按需解析直接或传递导入。对同一个包名要求不同版本或指向不同目录会报错。仅使用本地文件，编译器不会下载依赖。
- `import("tools")` 对应工具包的 `lib.bid`，`import("tools.math")` 对应 `math.bid`。工具包内部可以直接导入 `math`。同一文件只初始化一次。包内未显式声明的传递依赖不会自动加入当前包的搜索路径。本地同名模块与依赖指向不同文件时编译器报告冲突。
- `bid deps` 仍只列出源码文件。依赖内发生编译错误时，诊断会附上首次导入该文件的路径、行号和列号，并沿导入链回到入口。编译输出不能覆盖已加载的源码或清单。可运行的跨包测试见 [packages.cmake](../tests/packages.cmake)，增量编译见[工具链](10-toolchain.md)。

## 常见诊断

| 诊断中的文字 | 排查方法 |
| --- | --- |
| `unknown module` | 核对点分路径和模块根，用 `bid deps` 看引用从哪个文件开始 |
| `circular import` | 按诊断中的导入链寻找环。可以把双方共用的值或接口抽到第三个模块 |
| `conflicting versions` | 查看主项目和传递依赖的 `require` 行，统一同名包的精确版本 |
| `conflicting paths` | 同名同版本的依赖必须指向同一个实际目录 |

远程仓库、版本范围选择和多版本并存仍待设计。
