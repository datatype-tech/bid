# 实战教程 · 统计 JSON 成绩文件

写一个名为 `grades` 的命令行工具。输入是一个 JSON 数组，每个元素是一门课的整数成绩。工具输出成绩数量、及格数量和平均分。文件不存在、JSON 损坏或成绩不合要求时，程序向标准错误报告原因并返回非零状态。

本例接着[安装与第一个程序](getting-started.md)操作，假定 `bid` 已在 `PATH` 中。所有命令在仓库根目录执行。

## 1. 准备输入

```sh
mkdir -p build/grades
printf '%s\n' '[50, 60, 80, 100]' > build/grades/scores.json
```

本例的输入约定是 1 至 10,000 个整数，每个值在 0 到 100 之间，60 分计入及格。这个上限也让总分不超过 1,000,000，在默认的 32 位整数范围内即可处理。程序会整体读取并解析文件，数组长度检查发生在解析之后，适合小文件。

## 2. 把成绩规则放进模块

保存为 `build/grades/rules.bid`。

```bid
private define("PASS_MARK", 60);

var valid(score) => score >= 0 && score <= 100;

var passed(score) => score >= PASS_MARK;
```

`private` 让分数线只在当前文件内可见。调用方只需要知道 `valid` 和 `passed` 的含义。可以在编写主程序前试一下边界值。

```sh
bid check --lib build/grades/rules.bid
bid eval --root build/grades 'import("rules").passed(59)'
bid eval --root build/grades 'import("rules").passed(60)'
```

两个表达式依次得到 `false` 和 `true`。关于模块根和可见性的细节见[模块与跨文件实现](05-modules.md)。

## 3. 读取文件并统计

保存为 `build/grades/main.bid`。

```bid
var std = import("std");
var rules = import("rules");

var fail(message) => {
    std.io.write_error(message + "\n");
    return 1;
}

var main() => {
    if (std.process.argc() != 2) {
        std.io.write_error("用法：grades 文件路径\n");
        return 2;
    }

    var path = std.result(std.process.arg(1));
    if (!path.ok) return fail(path.error);
    var file = std.result(std.fs.read(path.value));
    if (!file.ok) return fail(file.error);
    var parsed = std.result(std.json.parse(file.value));
    if (!parsed.ok) return fail(parsed.error);

    var scores = parsed.value;
    if (scores.kind() != "array") return fail("输入应为 JSON 数组");
    var count = scores.length();
    if (count < 1 || count > 10000) return fail("成绩数量应为 1 到 10000");

    var total = 0;
    var passed = 0;
    for (var i = 0; i < count; i++) {
        var item = scores.at(i);
        var score = std.result(item.integer());
        if (!score.ok) return fail("成绩必须是整数");
        if (!rules.valid(score.value)) return fail("成绩必须在 0 到 100 之间");
        if (rules.passed(score.value)) passed++;
        total += score.value;
    }

    var average = double(total) / double(count);
    print("共 {num} 门，及格 {num} 门，平均分 {double}\n", count, passed, average);
    return 0;
}
```

这里有几处容易写错的细节。

- `argc()` 包含程序名。用户提供的第一个参数从 `arg(1)` 开始。程序接收的相对文件路径基于启动时的工作目录。
- `std.result` 把本次操作的值和错误状态一起保存。先判断 `.ok`，再使用 `.value`，这样不会把读取失败与空文件混淆。
- 先确认根节点是数组，才按长度做下标遍历。对象也有长度，但本例不接受对象。
- `integer()` 要求 JSON 数字是能用当前整数宽度表示的整数形式。合法的零分与读取失败时的占位值都可能是 0，所以应检查 `score.ok`。本例有意拒绝 `60.0`、`6e1` 和 `"60"`。
- 两个操作数都转成 `double` 再相除，保留小数部分，也能在显式 `--num32` 模式下使用。提前拒绝空数组避免了分母为零。

## 4. 检查、运行与构建

```sh
bid deps build/grades
bid check build/grades
bid run build/grades -- build/grades/scores.json
bid build -O2 build/grades -o build/grades/grades
./build/grades/grades build/grades/scores.json
```

依赖顺序应为 `rules.bid`、`main.bid`。后两种运行方式的标准输出相同。

```text
共 4 门，及格 3 门，平均分 72.5
```

使用 `bid run` 时，`--` 前的选项交给编译器，后面的内容传给程序。直接运行生成的可执行文件就不用写这个分隔符。

## 5. 复查错误路径

将输入改为以下内容，分别查看错误消息和退出状态。每条命令执行后，可以在 Bash 中立即用 `echo $?` 查看状态。

| 输入 | 预期结果 | 退出状态 |
| --- | --- | --- |
| `[0, 59, 60, 100]` | 共 4 门，及格 2 门，平均分 54.75 | 0 |
| `[]` | 成绩数量应为 1 到 10000 | 1 |
| `{"score":90}` | 输入应为 JSON 数组 | 1 |
| `[88, "90"]` | 成绩必须是整数 | 1 |
| `[60.0]` | 成绩必须是整数 | 1 |
| `[101]` | 成绩必须在 0 到 100 之间 | 1 |
| `[1,]` | JSON 解析错误，含字节位置 | 1 |
| 未提供文件名 | 显示用法 | 2 |

例如，下面的命令会把错误写到终端，并打印退出状态 `1`。

```sh
printf '%s\n' '[101]' > build/grades/bad.json
./build/grades/grades build/grades/bad.json
echo $?
```

继续阅读[字符串与 JSON](text.md)、[标准库错误处理](07-standard-library.md)、[文件与进程](platform.md)和[自动化测试](math-test.md)。
