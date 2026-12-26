# 函数、闭包与嵌套对象

Bid 用相同的 `var` 和 `=>` 定义函数、方法与对象。以下规则适用于 0.5.0，闭包捕获、嵌套对象的自动创建与构造顺序仍可能在以后版本调整。

## 箭头函数与函数值

单表达式函数隐式返回表达式的结果。使用语句块时，用 `return` 返回结果。递归函数需要让编译器能从终止分支确定返回类型。终止分支可写在条件表达式的任意一侧。相互递归、直接尾递归与深度保护见[递归与递推](recursion.md)。

```bid
var add(a, b) => a + b;
var apply(f, x) => f(x);
var twice = (x) => x * 2;

var main() => {
    var plus = add;
    print("{num} {num}\n", plus(20, 22), apply(twice, 21));
}
```

程序输出 `42 42`。具名箭头函数和 Lambda 可以赋给定义项、作为参数传递、从函数返回或立即调用。项目模块里公开的函数也可以用作值，例如导入下一章的 [`arithmetic` 模块](05-modules.md)后使用 `apply(arithmetic.twice, 21)`。入口 `main` 只能由运行时调用。静态方法可以用 `T::f` 保存。保存实例方法时还会复制接收者，下文有完整例子。

函数值的静态类型包含函数声明的身份。两处分别写下的 Lambda 各有自己的类型。由同一函数特化中同一处 Lambda 创建的值可以有不同的捕获内容，且能互相赋值。

### 参数与返回类型

同一个函数可以用不同类型调用。编译器为实际使用的每组参数类型分别检查函数体并生成特化，下面两次调用分别返回 `num` 和 `str`。

```bid
var twice(x) => x + x;

var main() => {
    print("{num} {str}\n", twice(21), twice("ha"));
}
```

输出为 `42 haha`。如果调用 `twice(true)`，因为两个布尔值不能相加，调用不能通过类型检查。参数个数必须与声明一致，不能重复使用形参名。

同一次特化中的所有 `return` 必须给出一致的类型。有返回值的函数需要覆盖所有控制路径。无返回值的函数可以直接结束或用 `return;` 提前结束。赋值或传参时，数组和普通对象按值复制。集合句柄的副本仍指向同一个集合，见[自动内存管理](11-memory.md)。

## Lambda 和局部函数

```bid
var plus(base) => (value) => base + value;

var main() => {
    var n = 10;
    var read = () => n;
    n = 100;

    var add5 = plus(5);
    var twice(x) => {
        return x * 2;
    }
    print("{num} {num} {num}\n", read(), add5(37), twice(21));
}
```

输出为 `10 42 42`。创建闭包时按值保存实际使用的外层定义项。后续重新赋值不会改变快照。数组、对象、其他闭包和实例的 `this` 均可捕获。闭包可以离开创建它的作用域，连续调用如 `sum3(3)(4)(5)`。按值捕获的名称不可重新赋值。模块别名仍指向原模块，编译期宏直接展开。

局部命名函数也可以捕获值，并能通过自己的名称递归。局部函数遵守定义位置和块作用域。未调用的函数体仍检查名称、参数数量和可确定的类型约束。依赖实参的检查保留到调用处。见[闭包示例](../examples/closures.bid)和[函数值测试](../tests/callables.bid)。

### 显式引用捕获

在参数列表前写 `[&x, &y]` 可以共享两个可写绑定。可以指定可写局部变量、参数或根变量，不能重复、与形参重名或指定常量。未列出的外层名字仍按值捕获。

```bid
var counter(start) => [&start]() => start++;

var main() => {
    var next = counter(40);
    var same = next;
    print("{num} {num} {num}\n", next(), same(), next());
}
```

程序输出 `40 41 42`。`counter` 返回后，闭包仍可访问参数 `start`。把闭包赋给 `same` 时，两个函数值继续修改同一个计数器。引用捕获不能传给工作线程，见[运行时限制](09-runtime.md)和[引用捕获示例](../examples/references.bid)。

## 对象与构造函数

```bid
var Counter() => {
    var value = 0;
    var init(start) => { this.value = start; }
    var next() => {
        value++;
        return value;
    }
    var static limit() => 3;
}

var main() => {
    var counter = Counter(4);
    for (!Counter::limit()) print(counter.next());
}
```

示例输出 `567`，每次调用 `counter.next()` 都会修改当前实例。`Counter::limit()` 无需构造实例即可调用。

- 根函数体只含字段与子函数且至少有一个子函数时，编译器按对象结构处理。为兼容[早期示例](../tests/constructor_default.bid)，无参、非空、只含字段的根声明也作为对象。出现执行语句时，子函数是局部函数。`main` 始终是入口。
- 对象外层参数列表为空，构造参数写在 `init` 上。按从左到右的顺序求值实参，再按声明顺序初始化字段，最后自动调用一次构造函数。没有构造函数时只接受空实参列表。不能手动调用 `init` 或从构造器返回值。
- 字段可保存标量、数组、已定义对象、函数值与库句柄。实例方法可直接访问字段。与参数同名时建议使用 `this.value`。保留构造器 `init(value)` 中 `value = value;` 左侧指字段、右侧指参数的简写。
- 子函数默认公开。实例方法通过 `counter.next()` 调用，静态方法通过 `Counter::limit()` 调用。构造函数、实例方法和静态方法可以只写声明，再用 [`implement`](05-modules.md) 跨文件补全。

### 直接调用与保存方法

读取实例方法时会保存一份接收者副本。下面的 `next` 和 `again` 共享这份副本，`original` 保留自己的字段。

```bid
var Counter() => {
    var n = 0;
    var next() => n++;
}

var main() => {
    var original = Counter();
    var next = original.next;
    var again = next;
    print("{num} {num} {num}\n", next(), again(), original.next());
}
```

输出为 `0 1 0`。如果要一直更新原实例，请使用 `original.next()` 直接调用。

## 多层嵌套

```bid
var Outer() => {
    var Inner() => {
        var value = 1;
        var next() => value++;
        var static label() => "inner";
    }
}

var main() => {
    var first = Outer();
    var second = Outer.Inner();
    print("{str} {num} {num}\n", Outer.Inner::label(), first.Inner.next(), second.next());
}
```

示例输出 `inner 1 1`。嵌套路径各层用点连接，静态方法名前使用两个冒号。嵌套结构可以递归定义，受编译器嵌套深度保护。无 `init` 的嵌套对象还会在父实例中自动创建，每个父实例独立。嵌套对象声明或继承了 `init` 时，通过完整类型路径显式构造。嵌套类型不隐式持有外层实例。见[多层对象示例](../examples/nested.bid)。

## 单继承

```bid
var Base() => {
    var value = 0;
    var init(n) => { value = n; }
    var get() => value;
}

var Derived() extends Base => {
    var initial = value;
    var get() => value * 2;
}

var main() => print(Derived(21).get());
```

1. `extends` 后面指定一个已经定义的对象，允许模块和嵌套路径，如 `extends model.Base`。父对象的字段、实例方法和静态方法可在子对象上使用。
2. 子对象可以覆盖同名方法，需要保持参数数量和静态属性。不能隐藏继承的字段或嵌套对象。按接收者的静态类型选择方法。父方法内部的 `this` 仍按父类型解析。
3. 实参只求值一次。从最上层父对象开始，每一层先初始化本层字段，再调用本层 `init`。下一层的字段初始化可以读取已构造的父字段。
4. 子对象未声明 `init` 时沿用父构造参数。父构造器无参时子构造器可以自行声明参数。父构造器有参时子构造器必须保持参数数量，同一组实参自动传给父构造器。

示例中的 `initial` 等于 `21`，`Derived(21).get()` 返回 `42`。见[构造顺序与覆盖](../examples/inheritance.bid)。

## 多继承和父对象

`var Pair() extends Left, Right => { ... }` 按列表顺序构造各父对象，随后初始化本层字段并执行本层构造器。非零参数的构造器共享一次求值的实参，参数数量须一致。不同分支除 `init` 以外的同名成员会引起歧义。实例方法内的 `super` 指向首个直接父对象，`super.get()` 可以调用被覆盖的实现。见[多继承示例](../examples/multiple.bid)。

## 接口与动态函数

```bid
@interface var Transform() => { var call(x); }

var main() => {
    var f = Transform((x) => x * 2);
    print("{num} ", f(21));
    f = Transform((x) => x + 1);
    print(f.call(41));
}
```

示例输出 `42 42`。虽然两处 Lambda 各自有不同的静态类型，经过 `Transform(...)` 转换后，变量 `f` 的类型始终是 `Transform`。

`@interface` 声明公开实例方法的签名。转换 `I(value)` 时按名称和参数数量匹配，复制具体值到独立存储。接口值的副本共享该存储。编译器收集程序中转换到此接口的具体类型，为每个调用点检查各个实现，返回类型须一致。运行时依据实际保存的类型选择实现。无法收敛的递归特化会报错。

`call` 还允许把具名函数、Lambda、静态方法和绑定方法装入同一接口，用 `f(x)` 或 `f.call(x)` 调用。见[完整示例](../examples/interfaces.bid)。
