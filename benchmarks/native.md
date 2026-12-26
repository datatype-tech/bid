# 原生性能对照与优化复测

## 数值计算

Bid 0.5.0 使用 LLVM 18.1.3 生成本机程序，C 使用 GCC 13.3。两者均使用 `-O3`，采用同一算法、同一输入和相同宽度。C 禁止浮点乘加融合。每个程序预热后交替测量 7 次，报告原生子进程用户态 CPU 时间中位数，包含启动及一次输出，不含编译。每次运行核对输出，浮点相对误差容限为 1e-13。实测平台为 Linux x86-64，AMD EPYC 7A23，共享环境。Rust 工具链不可用，没有 Rust 实测数据。

| 任务 | Bid 毫秒 | C 毫秒 | Bid / C 耗时 |
| --- | ---: | ---: | ---: |
| i32 乘加取余 5,000 万轮 | 209.17 | 239.96 | 0.87 |
| i64 乘加取余 5,000 万轮 | 208.72 | 225.04 | 0.93 |
| f64 乘加递推 5,000 万轮 | 89.21 | 89.50 | 1.00 |
| 欧几里得算法 300 万组 | 137.98 | 137.37 | 1.00 |
| 定长数组更新 5,000 万次 | 62.69 | 63.79 | 0.98 |

这五个计算内核中，Bid 接近本机 GCC C。不同后端的代码生成也会影响差异。i64 测试的数值始终在 i32 范围内。未测字符串、分配密集型服务、真实网络或完整应用的跨语言性能。原始记录含用户时间及墙钟时间，见 [compare.csv](compare.csv)。

## 与上一轮的对照

下表使用 [stress.py](stress.py) 的进程墙钟耗时中位数和最大峰值 RSS。两次运行的系统负载不同，不能将全部时间变化归因于代码改动。详见[原始基线](baseline.csv)和[优化后的数据](optimized.csv)。

| 指标 | 上轮 | 本轮 |
| --- | ---: | ---: |
| 一百万轮临时列表峰值内存 | 155.25 MiB | 1.38 MiB |
| 一百万轮临时列表耗时 | 147.31 ms | 20.94 ms |
| 8,192 个模拟读取注册与取消 | 743.04 ms | 12.42 ms |
| 提交给模拟 poll 的描述符槽位 | 33,558,528 | 8,192 |
| 4,000 个函数的检查 | 238.09 ms | 196.59 ms |
| 1,000 个函数的检查 | 37.40 ms | 73.15 ms |
| 1,000 个函数 JIT 缓存命中 | 33.17 ms | 67.06 ms |

模块根名称使用哈希表。小项目检查和缓存命中仍需进一步分析。模拟队列每次非阻塞探测只提交目标描述符，取消按节点移除。真正等待时仍会轮询整个队列。该测试不能说明网络吞吐或尾延迟。

## 内存与验证范围

[编译期内存分析](../docs/11-memory.md)追踪局部别名和直接调用参数，自动复用局部集合与遍历快照。逃逸值和其他动态对象仍可能使用线程内存池。原生 FFI 需要调用者保证 ABI 正确。

[局部集合测试](../tests/automatic_memory.bid)覆盖提前返回、递归、循环跳转、别名、逃逸闭包、跨迭代保存和快照扩容。本次在 `-O0` 和 `-O3` 均记录到 24 次创建、103 次复用和 24 次释放。

将下方命令中的输入文件替换为 [memory_loop.bid](memory_loop.bid)，并用 `/usr/bin/time -f '%M KiB' build/drop_audit` 运行，即可测试一百万轮创建列表、别名传参和快照遍历。两个优化等级均记录到 2 次创建、1,999,998 次复用、2 次释放，进程峰值为 1,408 KiB。计数仅覆盖局部集合和遍历快照，不统计进程的其他内存分配。ASan 和 UBSan 用于编译器及 C 运行时，无法完整插桩 Bid 生成的机器码。LeakSanitizer 与真实 TCP 回环测试受运行环境限制。

## 复跑

在仓库根目录按[基线说明](README.md)构建 Release。以下比较脚本依赖 Python 3 和 GCC，检测到 rustc 时加入 Rust 版本。结果写入 build 目录。

```sh
python3 benchmarks/compare.py
python3 benchmarks/stress.py
for level in 0 3; do
    build/release/bid obj -O"$level" --no-cache tests/automatic_memory.bid -o build/audit.o
    cc -std=c17 benchmarks/drop_audit.c build/audit.o build/release/libbidrt.a \
        -Wl,--wrap=bid_local_collection,--wrap=bid_range_snapshot,--wrap=bid_drop_collection -lm -pthread -ldl -o build/drop_audit
    build/drop_audit
done
```
