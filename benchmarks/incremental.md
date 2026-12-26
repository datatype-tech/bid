# 编译缓存实测

在 Linux x86-64 上使用 LLVM 18 和 Release 版 Bid。运行 `python3 benchmarks/incremental.py`，脚本从 `build/release/bid` 启动独立进程，每轮使用新的 Bid 缓存目录，不清空系统文件缓存。下表为 5 轮墙钟耗时中位数，含进程启动和可执行文件链接，不含运行产物验证的时间。[逐次记录](incremental.csv)可与复测生成的 `build/incremental.csv` 对照。

入口依次调用 8 个模块，每个模块串联调用 125 个函数。编辑测试只改变第一个模块中的返回表达式，接口保持一致。脚本核验可执行文件输出和缓存命中信息，包括编辑后其他 7 个模块的复用情况。

| 构建方式（-O2） | 首次 | 无改动 | 编辑一个模块 |
| --- | ---: | ---: | ---: |
| 默认 | 197.01 ms | 56.07 ms | 187.76 ms |
| --incremental | 566.21 ms | 72.22 ms | 131.65 ms |

无改动时，默认构建复用完整目标文件，耗时减少约 72%。修改一个模块后，增量模式复用其余模块的机器码，比默认构建少用约 30% 的时间。独立优化各模块增加了首次构建成本。接口变化可能使所有模块失效。

单独运行 `check` 从 33.70 ms 降至 26.76 ms。默认构建后再导出同一程序的目标文件，`obj` 用时 26.79 ms。结果仅覆盖此合成项目，未与 Rust 或 C 进行同条件比较。

## 在小项目中查看命中

连续运行两次以下命令，第二次应出现两条 `module object hit`，运行程序输出 `250000 cm²`。

```sh
./build/bid build --incremental -O2 --cache-info examples/incremental -o build/area
./build/area
```
