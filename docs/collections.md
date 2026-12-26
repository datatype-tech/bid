# 列表、映射与集合

导入 `std.collections` 可以创建长度可变的容器。要保存顺序数据，使用列表。要按名称找值，使用映射。只需要判断一个名称是否出现过，使用集合。长度固定且元素类型确定时，也可用[数组](02-values-types.md)。

## 创建和访问列表

```bid
var std = import("std");
var c = import("std.collections");

var main() => {
    var scores = c.numbers();
    scores.push(18);
    scores.push(23);
    if (!scores.set(0, 19)) {
        std.io.write_error(std.error());
        return 1;
    }

    var total = 0;
    for (var score in scores) total += score;
    print("{num} scores, total = {num}\n", scores.length(), total);
    return 0;
}
```

输出为 `2 scores, total = 42`。先用 `push` 追加元素，再用 `set` 更新已有位置。空列表直接调用 `set(0, value)` 会越界。

| 创建方式 | 元素类型 | 读取越界时的值 |
| --- | --- | --- |
| `c.list()` 或 `c.strings()` | `str` | `""` |
| `c.numbers()` | `num` | `0` |
| `c.doubles()` | `double` | `0.0` |
| `c.bools()` | `bool` | `false` |

- `xs.push(value)` 在末尾追加，成功返回 `true`。
- `xs.get(i)` 读取下标 `i` 处的值。下标从 0 开始，必须小于 `xs.length()`。
- `xs.set(i, value)` 替换已有元素，成功返回 `true`，越界返回 `false`。

越界读取和写入都会设置库错误，可用 [std.result](07-standard-library.md) 检查。列表元素的类型由构造函数决定。浮点列表应传入 `1.0` 或 `double(n)`，不能直接传整数。

## 映射与集合

映射 `c.map()` 的键和值均为字符串。集合 `c.set()` 只保存字符串键。两者按插入顺序保存键，按字符串内容比较，大小写不同的键会分别保留。

```bid
var c = import("std.collections");

var main() => {
    var names = c.map();
    names.put("lang", "B");
    names.put("level", "intro");
    names.put("lang", "Bid");

    var tags = c.set();
    for (var tag in ["lang", "lang", "level"]) tags.add(tag);
    for (var key in tags) {
        if (names.has(key)) print("{str} = {str}\n", key, names.get(key));
    }
}
```

```text
lang = Bid
level = intro
```

| 操作 | 返回值及影响 |
| --- | --- |
| `names.put(key, value)` | 插入或覆盖，成功返回 `true`。覆盖不改变键的位置 |
| `names.get(key)` | 返回字符串。缺失时返回 `""` 并设置错误 |
| `tags.add(key)` | 去重插入。键已存在时也返回 `true`，长度不变 |
| `has(key)` | 映射和集合均支持。存在时返回 `true` |
| `key(i)` | 从零开始读取第 i 个键。越界返回 `""` 并设置错误 |
| `remove(key)` | 删除已有键返回 `true`，键不存在返回 `false`。删除后其余键保持原相对顺序 |

当前映射和集合按顺序查找键，查找开销随键数量增长。确认某个键是否存在时优先用 `has`，空字符串本身也可以是有效值。

## 共享、复制和遍历

所有容器都提供 `length()`、`clear()` 和 `snapshot()`。清空操作移除全部元素，没有返回值。赋值和传参共享同一个容器，`snapshot()` 才会生成独立副本。

```bid
var c = import("std.collections");

var main() => {
    var xs = c.numbers();
    xs.push(10);
    xs.push(20);
    var alias = xs;
    var saved = xs.snapshot();

    for (var x in xs) {
        alias.clear();
        print("{num} ", x);
    }
    print("left = {num}, saved = {num}\n", xs.length(), saved.length());
}
```

输出为 `10 20 left = 0, saved = 2`。进入 `for ... in` 时，编译器为列表保存元素快照，为映射和集合保存键快照。因此清空原列表不影响本次遍历。

遍历映射时，`names.get(key)` 仍然查询原映射的当前值。若循环体可能删除该键，又需要保留旧值，应先复制映射，再对副本遍历和读取。

可安全复用的局部容器与遍历快照会在函数返回时自动清理。手动创建的快照和逃逸集合可能保留到线程结束，详见[内存分析与自动释放](11-memory.md)。
