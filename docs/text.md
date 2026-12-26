# 字符串与 JSON

本页记录 0.5.0 已实现的接口。切片边界、空搜索串、JSON 重名键和数值转换采用本版暂定规则。请在下一次可能覆盖错误的操作前读取 `std.ok()` 和 `std.error()`。也可用 [std.result](07-standard-library.md) 保存结果。

## std.string

字符串不可变。接收字符串作为首参的函数也可用方法形式调用，例如 `text.slice(1, 3)` 等价于 `import("std.string").slice(text, 1, 3)`。位置从零开始，按 Unicode 码点计算。组合字符可能占多个码点，搜索时直接比较 UTF-8 内容。

```bid
var strings = import("std.string");

var main() => {
    var text = "你😀好";
    print("{num} {num} {str}\n", text.length(), text.bytes(), text.slice(1, 3));
    print("{str} {num}\n", text.replace("😀", "，"), text.find("好"));
    print("{str}\n", strings.from_codepoint(text.codepoint(1)));
}
```

上例依次输出 `3 10 😀好`、`你，好 2` 和 `😀`。

| 调用 | 结果和边界 |
| --- | --- |
| `text.length()`、`text.bytes()` | 分别返回码点数、UTF-8 字节数 |
| `text.at(i)`、`text.codepoint(i)` | 返回单个码点组成的字符串或该码点的整数值 |
| `text.byte_at(i)` | 使用字节下标，结果在 0 到 255 之间 |
| `text.slice(start, end)` | 取 `[start, end)`。要求 `0 <= start <= end <= text.length()` |
| `text.find(part)` | 返回首次出现的位置，找不到返回 -1，空串返回 0。两种情况都算成功 |
| `text.contains(part)`、`text.starts_with(part)`、`text.ends_with(part)` | 返回布尔值 |
| `text.replace(old, new)` | 从左到右替换所有不重叠的匹配项。`old` 不能为空，`new` 可为空 |
| `text.concat(other)`、`text.repeat(n)` | 拼接两个字符串或重复非负整数次 |
| `text.trim()` | 删除首尾 Unicode 空白 |
| `text.upper()`、`text.lower()` | 仅转换 ASCII 字母，保留其他字符 |
| `strings.from_codepoint(n)` | 将非零 Unicode 标量值转为字符串。拒绝代理码点和超出 U+10FFFF 的值 |
| `text.hex()`、`strings.from_hex(hex)` | 编码为小写十六进制，反向转换接受大小写。每两个数字对应一个字节。拒绝非法 UTF-8 和 NUL |

负下标、越界及转换失败时，字符串结果为空串，索引与码点查询结果为 -1，`std.ok()` 返回 `false`。例如 `"x".slice(1, 1)` 与 `"x".slice(1, 2)` 都返回空串，只有后者产生错误。原有的 `text.echo()` 仍按原文输出，不自动换行。

### 搜索与切片的错误处理

```bid
var std = import("std");

var main() => {
    var text = "AB";
    var empty = std.result(text.slice(2, 2));
    var outside = std.result(text.slice(2, 3));
    var missing = std.result(text.find("x"));
    print("{bool} {bool} {bool} {num}\n",
          empty.ok, outside.ok, missing.ok, missing.value);
}
```

输出为 `true false true -1`。长度为 2 的字符串可以在位置 2 处取空切片，但切片终点不能超过 2。搜索不存在的文本时，返回值 -1 已经表示没有匹配，不会设置错误。

## std.json

`json.parse(text)` 返回独立静态类型的 JSON 值。可用 `json.get(doc, "name")` 或 `doc.get("name")`。有效的 JSON `null` 可以用 `kind()` 查询。解析失败时返回无效句柄，调用方应先检查错误。向 JSON 函数传入无效句柄也会产生错误。

```bid
var std = import("std");
var json = import("std.json");

var main() => {
    var parsed = std.result(json.parse("{\"name\":\"Bid\",\"scores\":[40,2]}"));
    if (!parsed.ok) {
        print("{str}\n", parsed.error);
        return 1;
    }
    var doc = parsed.value;
    var scores = doc.get("scores");
    var total = scores.at(0).integer() + scores.at(1).integer();
    var result = doc.put("total", json.from_integer(total));
    print("{str}\n", result.encode());
    return 0;
}
```

输出为 `{"name":"Bid","scores":[40,2],"total":42}`，原始 `doc` 仍然只有两个成员。`std.result` 保存这一次解析的值和错误信息，后续调用不会覆盖 `parsed.error`。

| 调用 | 行为 |
| --- | --- |
| `json.parse(text)` | 接受完整单个 JSON 值及首尾空白。检查数字语法、转义、配对的 UTF-16 代理码点和结尾多余内容 |
| `json.error_offset()` | 最近一次解析失败时的 UTF-8 字节偏移，从 0 开始。尚未解析或最近一次解析成功时为 -1。读取时保留错误信息 |
| `value.encode()` | 输出紧凑 JSON，保留数字原文和成员顺序。字符串内的控制字符编码为 `\u00xx` |
| `json.quote(text)` | 返回包括一对双引号的 JSON 字符串文本 |
| `value.kind()` | 返回 `"null"`、`"boolean"`、`"number"`、`"string"`、`"array"` 或 `"object"` |
| `value.length()`、`value.at(i)` | 对象或数组的成员数，及按输入顺序从 0 开始的第 i 个值 |
| `obj.key(i)`、`obj.get(key)` | 第 i 个键名、指定键对应的值。保留重名键，按名称读取最后一个 |
| `value.string()`、`value.boolean()` | 读取字符串或布尔值。包含转义 NUL 的字符串可以重新编码，转换到 Bid 字符串时报告错误 |
| `value.integer()`、`value.number()` | 分别要求整数形式且可表示为当前 `num`，或可转换为有限 `double`。整数形式不允许小数点和指数 |
| `json.from_string(s)`、`json.from_integer(n)`、`json.from_number(n)`、`json.from_bool(b)`、`json.null()` | 构造标量值。`from_number` 接受整数或有限小数 |
| `json.array()`、`arr.append(value)` | 创建空数组，或生成追加了一个 JSON 值的新数组 |
| `json.object()`、`obj.put(key, value)` | 创建空对象，或生成新对象，移除同名成员后将新成员放到末尾 |

键缺失、越界、类型不匹配和数值转换超出范围都会设置错误。请检查 `std.ok()` 以区分失败与合法的零值、空字符串或 `false`。数组与对象最多嵌套 128 层，输入和编码结果最多 2,147,483,647 字节。JSON 值不可变，追加与更新会复制当前层的成员列表，子值共享。新值由线程内存池管理，可能保留至线程结束。

### 解析错误与数字转换

```bid
var std = import("std");
var json = import("std.json");

var main() => {
    var bad = std.result(json.parse("[0,]"));
    var offset = json.error_offset();
    var value = json.parse("1e2");
    var integer = std.result(value.integer());
    print("{bool} {num} {bool} {double}\n",
          bad.ok, offset, integer.ok, value.number());
}
```

输出为 `false 3 false 100`。数组末尾多了逗号，解析器在字节偏移 3 处遇到 `]`。应在下一次解析前单独保存 `error_offset()`，它不在 `std.result` 的三个字段中。`1e2` 是合法的 JSON 数字，带指数的写法不能通过 `integer()` 读取。JSON 文本中的整数不参与程序整数宽度推断，读取大整数时可在编译或运行命令中加 `--num64`。

可执行的正向与错误路径示例见 [text.bid](../tests/text.bid)。
