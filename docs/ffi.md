# std.ffi 与本机 C 函数

已知函数签名和库路径时，可使用 [std.native](native.md) 在构建时链接 C 或 C++ 库。需要运行中选择动态库时，使用本页的 `std.ffi`。

0.5.0 在 Linux 上提供一组暂定的固定 C 签名。程序执行到 `ffi.open` 才加载指定库，调用时通过 `dlsym` 解析符号。编译器只检查 Bid 一侧的实参类型与数量。

**只加载可信的本地库，并根据对应版本的 C 头文件核对函数原型。** 加载库本身可以运行原生初始化代码。`has` 只能检查符号地址，无法确认地址是否指向函数以及函数的类型。签名不匹配可能破坏内存或终止整个进程。原生代码与 Bid 程序在同一进程内执行，拥有相同权限。不要把不受信任的输入当作库路径或符号名。

示例假定 `bid` 已加入当前终端的 `PATH`，参见[命令行参考](cli.md)。

## 查询当前进程的符号

把示例保存为 `length.bid`，运行 `bid run length.bid`。程序在 Linux 进程中调用 C 库的 `size_t strlen(const char *)`。程序输出 `7 bytes, 2 code points`。

```bid
var std = import("std");
var ffi = import("std.ffi");

var main() => {
    var lib = ffi.process();
    if (!std.ok()) {
        print("{str}\n", std.error());
        return 1;
    }
    var text = "你😀";
    var size = lib.call_size("strlen", text);
    if (!std.ok()) {
        print("{str}\n", std.error());
        return 1;
    }
    print("{num} bytes, {num} code points\n", size, text.length());
    return lib.close() ? 0 : 1;
}
```

## 运行时打开共享库

在一个工作目录中创建 `scale.c` 和 `main.bid`。先把以下 C 函数保存到 `scale.c`。

```c
double scale(double x, double factor) {
    return x * factor;
}
```

将下面的程序保存到 `main.bid`。

```bid
var std = import("std");

var main() => {
    var lib = std.ffi.open("./scale.so");
    if (!std.ok()) {
        print("{str}\n", std.error());
        return 1;
    }
    var result = lib.call_double2("scale", 21.0, 2.0);
    if (!std.ok()) {
        print("{str}\n", std.error());
        return 1;
    }
    print("{double}\n", result);
    return lib.close() ? 0 : 1;
}
```

在这个目录执行以下命令。即时编译和预编译两次运行都会输出 `42`。

```sh
cc -std=c17 -fPIC -shared scale.c -o scale.so
bid run main.bid
bid build -O2 main.bid -o app
./app
```

构建 `app` 时无需 `--link scale.so`。若从其他目录启动程序，`./scale.so` 会在新的工作目录查找。找不到库时 `ffi.open` 设置错误，示例打印加载器的错误消息并返回 `1`。

## 句柄和生命周期

- `ffi.open(path)` 要求路径包含 `/`，例如 `./scale.so` 或绝对路径。相对路径以运行程序的工作目录为基准。运行库使用 `dlopen` 的 `RTLD_NOW | RTLD_LOCAL` 模式，依赖项由系统动态加载器解析。
- `ffi.process()` 获取当前进程的符号查询句柄。JIT 和本机程序已加载的库及导出符号可能不同。需要特定库时优先使用明确路径。
- 工作线程禁止调用 `std.ffi` 或捕获本机库句柄。请在主线程完成加载、调用和关闭。
- `lib.has(name)` 查询非空名称能否解析为非零地址。失败时返回 `false` 并设置错误。
- `lib.close()` 释放本次打开获得的句柄，返回布尔值。复制句柄共享状态，任一别名关闭后所有别名都失效。再次 `open` 得到独立句柄。正常退出时运行库会关闭尚未释放的句柄。若需检查关闭失败，请显式调用 `close`。
- 句柄方法也可写成模块调用，例如 `ffi.close(lib)`。打开失败返回无效句柄。使用无效句柄、重复关闭、查找失败或数值超出范围时，库设置错误，数值调用返回零。每次调用后可立即检查 `std.ok()` 和 `std.error()`。原生函数自身的返回码和错误约定由调用者解释。

### 保存错误信息

后续的 `lib.has`、`lib.close` 等调用会改写错误状态。如果失败后还有资源要关闭，请先把错误消息保存到局部变量，再执行清理。要检查函数签名，仍需查阅同一版本的 C 头文件。

## 固定签名

下表写出符号必须具有的 C 原型，用 `f` 代指符号名。仅支持普通 C 调用约定。字符串参数为只读、以 NUL 结尾的 UTF-8 字节串，原生函数不得写入、释放或留存该指针。

| Bid 调用 | C 原型 |
| --- | --- |
| `lib.call_i32_0(name)` | `int32_t f(void)` |
| `lib.call_i32(name, x)` | `int32_t f(int32_t)` |
| `lib.call_double(name, x)` | `double f(double)` |
| `lib.call_double2(name, x, y)` | `double f(double, double)` |
| `lib.call_size(name, text)` | `size_t f(const char *)` |
| `lib.call_text(name, text)` | `int32_t f(const char *)` |

`call_i32` 检查输入能否表示为 `int32_t`。`call_size` 要求结果不超过 2,147,483,647。两项限制在 `--num64` 下同样适用。双精度参数需传小数字面量或显式 `double(x)`。当前接口不传递可变参数、结构体、回调或原生返回指针。完整正反例见 [ffi.cmake](../tests/ffi.cmake)。
