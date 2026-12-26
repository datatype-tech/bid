# 输入输出与系统接口

本页记录 Linux 上可用的首批接口，签名和失败返回值暂定。可用 `var std = import("std");` 访问全部模块，也可用 `var fs = import("std.fs");` 单独导入。路径按程序的工作目录解析，和编译器的模块根目录无关。

文件、进程、网络等可能失败的操作会更新最近一次错误。成功时 `std.ok()` 为真，失败时可用 `std.error()` 取得说明。应在下一次可能失败的调用前检查结果。字符串失败返回 `""`，列表失败返回空列表，布尔操作失败返回 `false`。创建流或套接字失败会返回无效句柄。对无效、已关闭或模式错误的句柄操作同样报告错误。

## 读取一份文本文件

下例保存为 `read.bid`，在同一工作目录下准备一个 UTF-8 文本文件 `message.txt`。例如在空的示例目录中运行 `printf 'Hello, Bid!\n' > message.txt`，再运行 `bid run read.bid`，程序就会输出 `Hello, Bid!` 并换行。

```bid
var std = import("std");

var main() => {
    var result = std.result(std.fs.read("message.txt"));
    if (!result.ok) {
        std.io.write_error(result.error);
        return 1;
    }
    if (!std.io.write(result.value)) return 2;
    return 0;
}
```

文件缺失时，程序向标准错误写出原因，退出状态为 1。使用 [std.result](07-standard-library.md) 可区分空文件和读取失败，两者的 `.value` 都是空字符串。

## std.io

`printf` 的格式见[模块与输出](05-modules.md)。下面的接口直接处理 UTF-8 文本，拒绝无效编码和 NUL 字节。字符串写入不自动换行。

| 调用 | 返回和行为 |
| --- | --- |
| `stdin()`、`stdout()`、`stderr()` | 分别取得标准输入、输出、错误流，不能关闭 |
| `open(path, mode)` | 返回流。模式 `"r"` 只读、`"w"` 覆盖写、`"a"` 追加写。写入时可创建文件 |
| `read_line()`、`read(stream)`、`read_line(stream)` | 从标准输入或指定流读取一行，去掉行尾 LF 或 CRLF，文件末尾返回空字符串 |
| `eof(stream)` | 返回读取时是否已经遇到文件末尾。最后一行没有换行符时可同时返回文本并到达末尾 |
| `write(text)`、`write_error(text)` | 写入标准输出或标准错误，返回是否成功 |
| `put(stream, text)`、`write(stream, text)` | 向指定流写入文本，返回是否成功 |
| `flush(stream)`、`close(stream)` | 刷新可写流或关闭自行打开的流，返回是否成功。缓存写入错误也可能在此时报告 |

句柄复制后共享状态。关闭任一别名后其他别名也失效。程序正常结束时统一回收未关闭的文件和套接字。需要及早释放资源或检查写入结果时应显式关闭。流和套接字可直接调用相应方法，如 `stream.read()`、`stream.close()`。

### 区分空行与文件末尾

`read_line` 遇到空行和文件末尾都会返回空字符串。用 `eof()` 区分它们，再检查本次读取的内容，就不会漏掉没有换行符的最后一行。

```bid
var std = import("std");

var main() => {
    var input = std.io.stdin();
    var count = 0;
    while (true) {
        var line = std.result(input.read_line());
        if (!line.ok) {
            std.io.write_error(line.error);
            return 1;
        }
        if (input.eof() && line.value == "") break;
        count++;
    }
    print("{num} lines\n", count);
    return 0;
}
```

保存为 `lines.bid` 后运行 `printf 'first\n\nlast' | bid run lines.bid`，得到 `3 lines`。示例从文件加载程序，把标准输入留给了程序读取。若用 `bid run -` 从标准输入提供源码，编译器本身会先读到文件末尾。

## std.fs 和 std.path

| 调用 | 返回和行为 |
| --- | --- |
| `fs.cwd()` | 返回当前工作目录 |
| `fs.read(path)` | 读取完整 UTF-8 文本，保留换行 |
| `fs.write(path, text)`、`fs.append(path, text)` | 覆盖或追加文本，按需创建文件，返回是否成功 |
| `fs.exists(path)`、`fs.is_dir(path)` | 判断目标存在或为目录。缺失时返回假且 `std.ok()` 为真 |
| `fs.list(path)` | 按系统顺序返回目录内的名称列表，不含 `.`、`..`，不递归 |
| `fs.mkdir(path)` | 创建一级目录，已存在时报错 |
| `fs.remove(path)` | 删除文件或空目录 |
| `fs.rename(from, to)` | 按系统规则改名，可替换已有目标。以上三项返回是否成功 |
| `path.normalize(path)` | 合并斜线、去掉 `.`、消去可抵消的 `..`。空路径变成 `.`，绝对路径无法越过根 |
| `path.join(base, path)` | 拼接并规范化。第二个参数是绝对路径时忽略第一个参数 |
| `path.dirname(path)`、`path.basename(path)` | 取规范化后路径的目录或末段。根目录两者均返回 `/` |
| `path.is_absolute(path)` | 判断路径是否以 `/` 开头 |

路径处理仅按字符串进行，不访问磁盘或解析符号链接。`path.join("project/src", "../data.txt")` 得到 `project/data.txt`，`path.join("project", "/etc")` 得到 `/etc`。只做规范化无法保证路径仍位于给定目录内。

## std.time 和 std.random

- `time.now()` 返回 Unix 时间戳，`time.monotonic()` 返回单调时钟读数。两者均为以秒为单位的 `double`，失败返回 `0.0`。
- `time.elapsed(start)` 计算从上一次单调时钟读数 `start` 到现在的秒数。`time.duration(start, end)` 计算两个时间点的差 `end - start`，应使用同一时钟。负持续时间或非有限值会报告错误并返回 `0.0`。
- `time.sleep(seconds)` 同步等待，接受范围为 0 到 2147483647 秒的整数或小数，返回是否成功。
- `random.seed(n)` 用整数重置伪随机序列，默认种子为 0。同一种子和调用顺序可以重放结果。该生成器适用于测试和模拟，不适合生成密钥等安全用途。
- `random.next()` 返回 0 至 2147483647 的整数，`random.unit()` 返回区间 `[0.0, 1.0)` 内的小数。`random.range(low, high)` 从整数区间 `[low, high)` 取值，空区间报告错误并返回 0。种子和区间边界在 `--num64` 模式下支持有符号 64 位整数。
- `random.secure_hex(bytes)` 单独调用 Linux `getrandom` 读取指定字节数的系统随机数据，返回长度为 `2 * bytes` 的小写十六进制字符串。该接口独立于可设种子的序列。负数、超过 16 MiB 或系统调用失败时返回空字符串并设置错误，不使用伪随机序列补充数据。请求 0 字节时返回空字符串且成功。结果遵循普通字符串的内存生命周期。

以下程序检查相同种子是否产生同样的第一次抽样，并验证计时结果。

```bid
var std = import("std");

var main() => {
    var start = std.time.monotonic();
    if (!std.ok()) return 1;
    std.random.seed(42);
    var first = std.random.range(1, 7);
    std.random.seed(42);
    var second = std.random.range(1, 7);
    var elapsed = std.result(std.time.elapsed(start));
    if (!elapsed.ok) return 2;
    print("{bool} {bool}\n", first == second, elapsed.value >= 0.0);
    return 0;
}
```

正常输出为 `true true`。`time.elapsed` 要求传入非负且不晚于当前读数的单调时钟值。

## std.process

可使用 `bid run app.bid -- --name "two words"` 或在编译后执行 `./app --name "two words"`。两者的 `process.argc()` 均为 3。

- `argc()` 包含程序名。`arg(i)` 从 0 开始，索引 0 为源码路径或本机程序名。索引越界会报告错误。`args()` 返回不含程序名的字符串列表。
- `env(name)` 获取环境变量，未设置时报告错误。
- `run(executable, args)` 同步启动子进程并等待结束。参数为字符串列表，不含程序名，按原样逐项传递。使用系统 PATH 查找程序，继承环境和标准流。通过 `io.open` 打开的流和 `net` 创建的套接字会在子进程载入新程序时关闭。正常退出时返回退出码，非零退出码也代表成功获取了状态。启动、等待失败或子进程被信号终止时返回 -1 并报告错误。

```bid
var std = import("std");
var main() => {
    var args = std.collections.strings();
    args.push("hello Bid");
    return std.process.run("echo", args);
}
```

该示例要求 `PATH` 中有可执行文件 `echo`，正常输出 `hello Bid` 并换行。一个列表元素就是一个参数，含空格也不需要额外加引号。标准库不会自动调用 shell 展开通配符或解析管道。

## std.net

下表是同步 TCP 接口，支持 IPv4 和 IPv6。连接、等待客户端和收发均可能阻塞。异步接口见下节。两者均未提供内置超时或加密层。

| 调用 | 返回和行为 |
| --- | --- |
| `listen(host, port)` | 在指定地址监听。端口 0 由系统选择，局部测试可使用 `"127.0.0.1"` |
| `address(socket)`、`port(socket)` | 返回套接字绑定的本机 IP 地址和端口，端口查询失败返回 0 |
| `connect(host, port)` | 连接主机名或 IP 地址，端口范围为 1 至 65535 |
| `accept(listener)` | 等待并返回已连接的套接字，原监听套接字继续有效 |
| `send(socket, text)` | 写出整个 UTF-8 字符串，返回是否成功，不附带消息边界 |
| `receive(socket, bytes)` | 读取指定字节数或读到对方关闭，最多 16 MiB。返回文本。若长度切断 UTF-8 码点或含 NUL，已读字节会被消费并报告错误 |
| `close(socket)` | 关闭套接字，返回是否成功 |

使用 `text.bytes()` 获取传输长度。两个端点需要事先约定长度或结束条件。完整的本机回环通信、文件流、进程及错误检查示例见 [loopback.bid](../tests/loopback.bid)、[platform.bid](../tests/platform.bid) 和[测试环境](../tests/platform.cmake)。

## 异步 TCP

`net.connect_async(ip, port)`、`listener.accept_async()`、`socket.send_async(text)` 和 `socket.receive_async(bytes)` 都返回 Future。首次调用 `poll()` 或 `.await` 才启动对应操作。异步连接只接受数字 IP 地址，普通函数仍同步执行。工作线程、非阻塞探测、取消和完整的本机收发程序见[工作线程与异步 TCP](concurrency.md)。
