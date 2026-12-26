# 工作线程与异步 TCP

计算密集的独立任务可以用 `std.thread` 分配给工作线程。等待多个 TCP 连接时，可在同一个线程内用 `std.net` 的 Future 推进网络操作。两者的启动时机和获取结果的规则不同。

| 选择 | 何时开始 | 探测进度 | 获取结果 |
| --- | --- | --- | --- |
| 工作线程 | `thread.spawn(fn)` 成功后即可运行 | `task.ready()` | `task.join()`，可以重复读取 |
| TCP Future | 第一次 `poll()` 或 `.await` | `future.poll()` | `future.await` 或 `future.await()`，只能读取一次 |

## std.thread

`spawn` 要求回调无参数并返回整数。可用闭包传入局部数据。下面的两个任务通过同一个原子整数累加各自的结果。

```bid
var std = import("std");

var main() => {
    var total = std.atomic.create(0);
    var values = [1, 2, 3];
    var work = () => {
        for (var x in values) total.add(x * x);
        return values.length();
    };
    var first = std.result(std.thread.spawn(work));
    if (!first.ok) {
        std.io.write_error(first.error);
        return 1;
    }
    var second = std.result(std.thread.spawn(work));
    if (!second.ok) {
        std.io.write_error(second.error);
        return 1;
    }
    var count = first.value.join() + second.value.join();
    print("{num} terms, total = {num}\n", count, total.load());
    return 0;
}
```

输出为 `6 terms, total = 28`。两个任务的调度顺序不固定。等待二者结束后再读取总和，就不会把中间值当成最终结果。

- `std.thread.spawn(fn)` 创建一个工作线程并返回任务句柄。启动失败会设置库错误，可用 [std.result](07-standard-library.md) 立即检查。
- `task.ready()` 不等待。任务完成或启动失败时都返回 `true`。结果是否有效仍要看启动状态或 `join()` 的错误状态。
- `task.join()` 等待线程结束并返回其整数结果。已结束的任务可重复读取。启动失败的任务返回 0 并再次报告错误。
- 主线程正常退出时，运行时会等待尚未回收的任务。每个线程各自保存库错误，`join()` 不会把工作线程内每次调用的错误信息传回。建议在回调内检查错误，并约定整数返回码。

### 编译期限制

回调可按值捕获局部标量、不可变字符串、定长标量数组，以及可共享的原子整数。按引用捕获、普通对象、其他函数值、动态集合、流和套接字不能作为共享的捕获值。使用 `define` 的编译期常量可以直接读取。假设模块中有 `var const n = 9;` 和 `var read() => n;`，把 `read` 传给 `spawn` 会因工作线程直接读取根变量而被拒绝。可以在父线程中写 `std.thread.spawn(() => n)`，由闭包在创建时按值捕获整数。

检查会沿回调调用的函数继续进行。工作线程不能创建对象或新闭包，不能使用接口派发或绑定实例方法。通过标准库函数表调用时，只允许 `std` 的基础错误接口、`std.atomic`、`std.math`、`std.string` 和 `std.time`。例如在回调中调用 `std.fs.read` 会收到 `worker cannot call std.fs`，即使放进辅助函数也一样。详见[线程检查实现](../src/worker.c)。

## std.atomic

`std.atomic.create(initial)` 返回原子整数句柄。复制句柄后，读写的仍是同一个数。

| 方法 | 操作与结果 |
| --- | --- |
| `counter.load()` | 读取当前值 |
| `counter.store(n)` | 写入新值，无返回值 |
| `counter.add(delta)` | 在一次原子操作中加上增量，返回加之前的值 |
| `counter.exchange(n)` | 写入新值，返回替换之前的值 |

例如初值为 10 时，`counter.add(3)` 返回 10，接着调用 `counter.exchange(0)` 返回 13。多个线程需要同时累加时应当使用 `add`。分别执行 `load` 和 `store` 的间隙可能有其他线程写入，导致更新丢失。

运行时使用 64 位原子整数，传回 Bid 的数值仍受程序所选 `num` 宽度限制。预计总数超出 32 位时可用 `--num64` 编译。更多用法见[工作线程示例](../examples/workers.bid)。

## std.net 的 Future

`std.net.listen(host, port)` 仍同步创建监听器。下面四个方法返回 Future。新建 Future 不立即发起网络操作。

| 创建方式 | 等待成功后的值 | 约束 |
| --- | --- | --- |
| `net.connect_async(ip, port)` | 已连接的套接字 | 使用 IPv4 或 IPv6 数字地址，端口为 1 至 65535 |
| `listener.accept_async()` | 接受的新连接 | 原监听器保持打开 |
| `socket.send_async(text)` | 整段发出后返回 `true` | 不附加换行符或消息边界 |
| `socket.receive_async(bytes)` | UTF-8 文本 | 读满指定字节或读到对端关闭，允许 0 至 16 MiB |

### 在一个进程内收发

示例使用 Linux 本机回环地址，需允许创建 TCP 套接字。端口写 0 让系统选择空闲端口。用 `bytes()` 取得 UTF-8 的实际传输字节数，避免把字符数当作字节数。

```bid
var std = import("std");
var net = import("std.net");

var main() => {
    var listener = net.listen("127.0.0.1", 0);
    if (!std.ok()) {
        std.io.write_error(std.error());
        return 1;
    }

    var incoming = listener.accept_async();
    incoming.poll();
    var client = net.connect_async("127.0.0.1", listener.port()).await;
    if (!std.ok()) return 2;
    var peer = incoming.await;
    if (!std.ok()) return 3;

    var text = "你好";
    var read = peer.receive_async(text.bytes());
    read.poll();
    if (!client.send_async(text).await) {
        read.cancel();
        return 4;
    }
    var message = std.result(read.await);
    if (!message.ok || message.value.bytes() != text.bytes()) return 5;
    print("{str}\n", message.value);

    if (!peer.close() || !client.close() || !listener.close()) return 6;
    return 0;
}
```

成功时输出 `你好`。程序先启动接收，再等待发送。若在同一线程中先等待接收完成，又打算等它返回后才发送，程序可能一直等下去。

### 探测、等待和取消

- `poll()` 非阻塞地推进当前操作。返回 `false` 表示操作仍在等待，返回 `true` 表示已有成功或失败结果。网络错误会在取出结果时报告。
- `.await` 等待目标完成。需要等待时，运行时用 Linux `poll` 推进同一线程内已经启动的网络操作。只创建了 Future 而没有调用过 `poll()` 或 `.await` 的操作不会自动开始。
- 同一个连接可以同时挂起一次读取和一次写入。同一方向还有操作未完成时，再启动第二个会得到错误。应先完成或取消操作，再关闭套接字。同步收发也应避开同方向的异步操作。
- `cancel()` 对未启动或等待中的操作返回 `true`，并释放相关的临时缓冲区或未建立的连接。已经传输的字节无法撤销。已完成、已取消或已取过结果时再取消会返回 `false`。
- 取出结果失败时，连接操作返回无效句柄，发送返回 `false`，接收返回空串。接收的字节包含 NUL 或不完整的 UTF-8 字符时也会报错。对方提前关闭时可能正常返回较短的文本，需要调用方按协议检查长度。
- 复制 Future 仅创建别名。任何一个别名取得结果后，再次等待或探测都会报告 `future already consumed`。

下面的例子在连接启动前就取消，不需要任何服务端。

```bid
var std = import("std");

var main() => {
    var pending = std.net.connect_async("127.0.0.1", 80);
    var other = pending;
    print("{bool}\n", pending.cancel());
    var first = std.result(other.await);
    print("{str}\n", first.error);
    var second = std.result(pending.await);
    print("{str}\n", second.error);
}
```

```text
true
async network: future cancelled
future already consumed
```

当前 Future 仅适用于上述网络操作。普通函数仍同步执行，没有通用 `async` 函数、后台调度线程或内置超时。同步接口与 TCP 消息边界见[系统接口](platform.md)，更多错误路径见[异步测试](../tests/async.bid)。
