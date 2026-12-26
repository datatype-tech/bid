# 标准库函数签名速查

需要查某个函数的返回类型时，可在此页搜索函数名。想看一段完整用法，请从各节的说明链接进入。此表覆盖 Bid 0.5.0 [库函数表](../src/library.c)中的所有重载，编译器单独处理的调用和常量在相应小节补充。

## 怎么读这张表

- 每个小节内省略模块前缀。例如 `std.fs` 下的 `read(str)` 表示 `std.fs.read(path)`，其中 `path` 是一个字符串。可用 `var std = import("std");` 引入模块。
- 表中的类型描述调用约束。写程序时只传值，不把类型写进参数列表。`num` 是程序选择宽度的整数。`数值` 表示此处接受 `num` 或 `double`，`void` 表示没有返回值。
- `list<T>`、`future<T>` 中的尖括号说明元素或结果类型。这里的写法仅用于查表。`() => bool` 表示无参数且返回布尔值的回调。
- 很多操作支持以首个参数为接收者的方法写法。例如 `std.collections.push(xs, 3)` 可以写作 `xs.push(3)`，`std.json.get(doc, "name")` 可以写作 `doc.get("name")`。各模块的详情页会给出适用形式和限制。
- 出错时的返回值可能仍是合法的零值或空字符串。请结合[错误状态与结果](07-standard-library.md)判断。

以下各节按常用场景排列，共列出 196 个函数签名（含重载和别名）。平台相关接口以 Linux 版运行时为准。

## std · 错误状态

[用法与限制](07-standard-library.md)　`std.result(expr)` 是编译器提供的特殊调用。它要求表达式有返回值，产生含有 `.value`、`.ok`、`.error` 的结果。

| 调用参数 | 返回类型 |
| --- | --- |
| `ok()` | `bool` |
| `error()` | `str` |
| `clear_error()` | `void` |

## std.io · 输入输出

[用法与限制](platform.md)　`std.io.printf` 和 `print` 由编译器检查格式串，两者均无返回值，详见[格式占位符](05-modules.md)。`read_line()` 读取标准输入，带流参数的形式读取指定流。

| 调用参数 | 返回类型 |
| --- | --- |
| `read_line()` | `str` |
| `write(str)` | `bool` |
| `write_error(str)` | `bool` |
| `stdin()` | `stream` |
| `stdout()` | `stream` |
| `stderr()` | `stream` |
| `open(str, str)` | `stream` |
| `read(stream)` | `str` |
| `read_line(stream)` | `str` |
| `put(stream, str)` | `bool` |
| `write(stream, str)` | `bool` |
| `flush(stream)` | `bool` |
| `eof(stream)` | `bool` |
| `close(stream)` | `bool` |

## std.string · 字符串

[用法与限制](text.md)　按码点定位用 `at`、`codepoint`、`slice` 和 `find`，按 UTF-8 字节定位用 `byte_at`。字符串还可用编译器提供的 `text.echo()` 输出。

| 调用参数 | 返回类型 |
| --- | --- |
| `length(str)` | `num` |
| `bytes(str)` | `num` |
| `byte_at(str, num)` | `num` |
| `slice(str, num, num)` | `str` |
| `at(str, num)` | `str` |
| `codepoint(str, num)` | `num` |
| `from_codepoint(num)` | `str` |
| `hex(str)` | `str` |
| `from_hex(str)` | `str` |
| `find(str, str)` | `num` |
| `contains(str, str)` | `bool` |
| `starts_with(str, str)` | `bool` |
| `ends_with(str, str)` | `bool` |
| `concat(str, str)` | `str` |
| `replace(str, str, str)` | `str` |
| `repeat(str, num)` | `str` |
| `trim(str)` | `str` |
| `upper(str)` | `str` |
| `lower(str)` | `str` |

## std.json · JSON 值

[用法与限制](text.md)　`json` 是运行时 JSON 值。`put` 和 `append` 返回更新后的新值，原值不变。读取字段前先检查解析是否成功。

| 调用参数 | 返回类型 |
| --- | --- |
| `parse(str)` | `json` |
| `error_offset()` | `num` |
| `encode(json)` | `str` |
| `quote(str)` | `str` |
| `kind(json)` | `str` |
| `length(json)` | `num` |
| `get(json, str)` | `json` |
| `at(json, num)` | `json` |
| `key(json, num)` | `str` |
| `string(json)` | `str` |
| `number(json)` | `double` |
| `integer(json)` | `num` |
| `boolean(json)` | `bool` |
| `from_string(str)` | `json` |
| `from_number(double)` | `json` |
| `from_number(num)` | `json` |
| `from_integer(num)` | `json` |
| `from_bool(bool)` | `json` |
| `null()` | `json` |
| `array()` | `json` |
| `object()` | `json` |
| `append(json, json)` | `json` |
| `put(json, str, json)` | `json` |

## std.collections · 列表、映射与集合

[用法与限制](collections.md)　下表按容器类型列出各个重载。`list()` 等同于 `strings()`。无参 `set()` 创建字符串集合，带三个参数的 `set` 更新已有列表元素。

| 调用参数 | 返回类型 |
| --- | --- |
| `list()` | `list<str>` |
| `strings()` | `list<str>` |
| `numbers()` | `list<num>` |
| `doubles()` | `list<double>` |
| `bools()` | `list<bool>` |
| `map()` | `map<str,str>` |
| `set()` | `set<str>` |
| `length(list<str>)` | `num` |
| `clear(list<str>)` | `void` |
| `snapshot(list<str>)` | `list<str>` |
| `push(list<str>, str)` | `bool` |
| `get(list<str>, num)` | `str` |
| `set(list<str>, num, str)` | `bool` |
| `length(list<num>)` | `num` |
| `clear(list<num>)` | `void` |
| `snapshot(list<num>)` | `list<num>` |
| `push(list<num>, num)` | `bool` |
| `get(list<num>, num)` | `num` |
| `set(list<num>, num, num)` | `bool` |
| `length(list<double>)` | `num` |
| `clear(list<double>)` | `void` |
| `snapshot(list<double>)` | `list<double>` |
| `push(list<double>, double)` | `bool` |
| `get(list<double>, num)` | `double` |
| `set(list<double>, num, double)` | `bool` |
| `length(list<bool>)` | `num` |
| `clear(list<bool>)` | `void` |
| `snapshot(list<bool>)` | `list<bool>` |
| `push(list<bool>, bool)` | `bool` |
| `get(list<bool>, num)` | `bool` |
| `set(list<bool>, num, bool)` | `bool` |
| `length(map<str,str>)` | `num` |
| `clear(map<str,str>)` | `void` |
| `snapshot(map<str,str>)` | `map<str,str>` |
| `length(set<str>)` | `num` |
| `clear(set<str>)` | `void` |
| `snapshot(set<str>)` | `set<str>` |
| `put(map<str,str>, str, str)` | `bool` |
| `get(map<str,str>, str)` | `str` |
| `add(set<str>, str)` | `bool` |
| `has(map<str,str>, str)` | `bool` |
| `has(set<str>, str)` | `bool` |
| `remove(map<str,str>, str)` | `bool` |
| `remove(set<str>, str)` | `bool` |
| `key(map<str,str>, num)` | `str` |
| `key(set<str>, num)` | `str` |

## std.math · 数学运算

[用法与限制](math-test.md)　常量 `pi`、`PI`、`e`、`E` 都是 `double`。有多个重载时优先匹配整数版本。例如 `min(2, 3)` 得到整数，`min(2, 3.5)` 得到浮点数。

| 调用参数 | 返回类型 |
| --- | --- |
| `sqrt(数值)` | `double` |
| `floor(数值)` | `double` |
| `ceil(数值)` | `double` |
| `round(数值)` | `double` |
| `trunc(数值)` | `double` |
| `sin(数值)` | `double` |
| `cos(数值)` | `double` |
| `tan(数值)` | `double` |
| `log(数值)` | `double` |
| `exp(数值)` | `double` |
| `pow(数值, 数值)` | `double` |
| `abs(num)` | `num` |
| `min(num, num)` | `num` |
| `max(num, num)` | `num` |
| `abs(数值)` | `double` |
| `min(数值, 数值)` | `double` |
| `max(数值, 数值)` | `double` |
| `finite(数值)` | `bool` |

## std.test · 断言和测试

[用法与限制](math-test.md)　`run()` 与 `report()` 是同一个测试报告操作。回调在报告时执行。

| 调用参数 | 返回类型 |
| --- | --- |
| `assert(bool, str)` | `void` |
| `register(str, () => bool)` | `void` |
| `report()` | `num` |
| `run()` | `num` |

## std.fs · 文件系统

[用法与限制](platform.md)　`list` 返回字符串列表。区分空文件和读取失败时，应检查 `std.ok()` 或使用 `std.result`。

| 调用参数 | 返回类型 |
| --- | --- |
| `read(str)` | `str` |
| `write(str, str)` | `bool` |
| `append(str, str)` | `bool` |
| `exists(str)` | `bool` |
| `is_dir(str)` | `bool` |
| `list(str)` | `list<str>` |
| `mkdir(str)` | `bool` |
| `remove(str)` | `bool` |
| `rename(str, str)` | `bool` |
| `cwd()` | `str` |

## std.path · 路径

[用法与限制](platform.md)　这些函数对路径文本进行运算，路径存在性由 `std.fs.exists` 查询。

| 调用参数 | 返回类型 |
| --- | --- |
| `join(str, str)` | `str` |
| `normalize(str)` | `str` |
| `basename(str)` | `str` |
| `dirname(str)` | `str` |
| `is_absolute(str)` | `bool` |

## std.time · 时间

[用法与限制](platform.md)　时间和时长以秒为单位。`elapsed` 的起点应取自 `monotonic`。

| 调用参数 | 返回类型 |
| --- | --- |
| `now()` | `double` |
| `monotonic()` | `double` |
| `elapsed(数值)` | `double` |
| `duration(数值, 数值)` | `double` |
| `sleep(数值)` | `bool` |

## std.random · 随机数

[用法与限制](platform.md)　`range` 接收下界和不包含的上界。`secure_hex` 的参数是字节数，成功时返回两倍长度的十六进制文本。

| 调用参数 | 返回类型 |
| --- | --- |
| `seed(num)` | `void` |
| `next()` | `num` |
| `range(num, num)` | `num` |
| `unit()` | `double` |
| `secure_hex(num)` | `str` |

## std.process · 参数、环境与子进程

[用法与限制](platform.md)　参数下标 0 表示程序名。`args()` 列表不包含程序名。`run` 的第二个参数必须是字符串列表。

| 调用参数 | 返回类型 |
| --- | --- |
| `argc()` | `num` |
| `arg(num)` | `str` |
| `args()` | `list<str>` |
| `env(str)` | `str` |
| `run(str, list<str>)` | `num` |

## std.thread · 工作线程

[用法与限制](concurrency.md)　`spawn` 接收无参数、返回整数的函数值。回调的捕获和可调用函数受到编译器检查。

| 调用参数 | 返回类型 |
| --- | --- |
| `spawn(() => num)` | `task` |
| `join(task)` | `num` |
| `ready(task)` | `bool` |

## std.atomic · 原子整数

[用法与限制](concurrency.md)　`add` 和 `exchange` 的返回值含义见[原子整数操作](concurrency.md)。

| 调用参数 | 返回类型 |
| --- | --- |
| `create(num)` | `atomic` |
| `load(atomic)` | `num` |
| `store(atomic, num)` | `void` |
| `add(atomic, num)` | `num` |
| `exchange(atomic, num)` | `num` |

## std.net · 同步与异步 TCP

[用法与限制](concurrency.md)　`future<T>` 记录待完成的操作。接收操作会尝试读取指定字节数，对端关闭后可能提前结束。获取结果也可写成 `f.await`，同一 Future 只能取一次结果。

| 调用参数 | 返回类型 |
| --- | --- |
| `listen(str, num)` | `socket` |
| `connect(str, num)` | `socket` |
| `accept(socket)` | `socket` |
| `port(socket)` | `num` |
| `address(socket)` | `str` |
| `send(socket, str)` | `bool` |
| `receive(socket, num)` | `str` |
| `close(socket)` | `bool` |
| `connect_async(str, num)` | `future<socket>` |
| `accept_async(socket)` | `future<socket>` |
| `receive_async(socket, num)` | `future<str>` |
| `send_async(socket, str)` | `future<bool>` |
| `poll(future<socket>)` | `bool` |
| `cancel(future<socket>)` | `bool` |
| `await(future<socket>)` | `socket` |
| `poll(future<str>)` | `bool` |
| `cancel(future<str>)` | `bool` |
| `await(future<str>)` | `str` |
| `poll(future<bool>)` | `bool` |
| `cancel(future<bool>)` | `bool` |
| `await(future<bool>)` | `bool` |

## std.ffi · 动态库

[用法与限制](ffi.md)　`library` 表示本机动态库句柄。这里列出的是 Bid 一侧的参数和返回类型，实际 C 函数的宽度与签名要求见[固定签名](ffi.md)。

| 调用参数 | 返回类型 |
| --- | --- |
| `open(str)` | `library` |
| `process()` | `library` |
| `has(library, str)` | `bool` |
| `close(library)` | `bool` |
| `call_i32(library, str, num)` | `num` |
| `call_i32_0(library, str)` | `num` |
| `call_double(library, str, double)` | `double` |
| `call_double2(library, str, double, double)` | `double` |
| `call_size(library, str, str)` | `num` |
| `call_text(library, str, str)` | `num` |

## std.native · 编译期原生调用

`std.native.call(symbol, signature, ...)` 由编译器按签名逐项检查。返回类型由签名决定，没有固定的参数列表。例如 `std.native.call("example_add", "i32(i32,i32)", 19, 23)` 产生 `num`。请在链接时提供定义该符号的库或源码，见[原生链接](native.md)与[绑定生成器](native-bind.md)。

## 相关参考

- [标准库用法索引](07-standard-library.md)
- [基础类型与转换](02-values-types.md)
- [错误与资源生命周期](09-runtime.md)
