# 认识 Bid

Bid 是一门静态类型语言。你用 `var` 声明值和函数，编译器根据初始化表达式和调用参数推断类型。可以直接运行源文件，也可以生成独立的可执行程序。本手册说明 Bid 0.5.0，示例默认使用 Linux 本机编译器和自动整数宽度。

## 读懂一个程序

把以下内容保存为 `scores.bid`。程序遍历三个分数，统计其中达到及格线的个数。

```bid
var count_passed(scores, limit) => {
    var passed = 0;
    for (var score in scores) {
        if (score >= limit) passed++;
    }
    return passed;
}

var main() => {
    var const scores = [72, 55, 90];
    print("{num} of {num} passed\n", count_passed(scores, 60), scores.length());
}
```

输出是 `2 of 3 passed`。这里有四个常用规则。

- `main` 是无参数入口。函数体用 `=>` 引出，花括号内可以写多条语句。
- `var const` 声明只读的名字。`scores` 是长度为 3 的整数数组，`score` 在每轮循环中取得一个整数。
- 调用 `count_passed(scores, 60)` 时，编译器知道两个参数分别是数组和整数，并从 `return passed;` 推断结果为整数。
- `print` 在编译时检查占位符和实参。`\n` 表示换行。

## 检查、运行与编译

以下命令假设 `bid` 已加入当前终端的 `PATH`。若直接使用仓库构建目录，可在仓库根目录下把 `bid` 换成 `./build/bid`。

```sh
bid check scores.bid
bid run scores.bid
bid build -O2 scores.bid -o scores
./scores
```

`check` 只检查程序。`run` 默认通过 LLVM 即时编译（JIT）运行，程序使用原生调用时会先链接临时可执行文件。`build` 提前编译（AOT）并保留产物。二者共用类型检查和 LLVM 代码生成。编译选项与缓存见[工具链](10-toolchain.md)。

## 继续学习

| 目标 | 阅读 |
| --- | --- |
| 了解赋值、数值、数组和字符串 | [值与类型](02-values-types.md) · [词法与表达式](08-syntax.md) |
| 控制执行顺序、封装可复用代码 | [控制流](03-control-flow.md) · [函数与对象](04-functions-objects.md) |
| 把程序拆成多个文件 | [模块和本地包](05-modules.md) · [注解与宏](06-metaprogramming.md) |
| 处理文件、网络和外部库 | [标准库](07-standard-library.md) · [原生 C/C++ 接口](native.md) |
| 理解内存与错误行为 | [运行时](09-runtime.md) · [编译期内存分析](11-memory.md) |

## 版本边界

Bid 不引入运行时垃圾回收器。部分局部集合由编译器自动安排复用和释放，其他动态分配可能保留至线程结束。语言设计中尚未定案的部分单列在[设计记录](language-design.md)。
