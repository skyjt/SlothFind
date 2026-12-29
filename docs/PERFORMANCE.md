# SlothFind 1.0.0 的百万项搜索实测

[返回项目首页](../README.md) · [构建与测速日志](https://github.com/skyjt/SlothFind/actions/runs/52414522608) · [逐轮分位数和示例原始耗时](benchmark-1.0.0.json) · [本次测试脚本](https://github.com/skyjt/SlothFind/blob/4c6e63ed92666aaf63f0216ee23fc873b5fc106a41bdc2604e49a938ccabbc5b/.github/workflows/verify-1-0.yml)

本次关注两个问题。第一次选中一个大目录，要多久才全部收录？已经收录后，换一个关键词，要多久才能看见正确的结果？

## 分开看第一次和下一次

- **首次扫描**时没有应用索引。从创建主窗口到状态变为「实时监听」，一次实测为 **5.615 秒**。此时核对过的目录项共 1,000,000 个。计时不含准备测试数据和启动进程。测试前已创建样本并用 `find` 遍历过，系统文件缓存保留。这里测的是扫描完成时间，首批匹配项在扫描途中就能显示。
- **持续搜索**时索引已经就绪。向输入框提交完整查询，直到 Qt 画完相应的结果视口或空结果提示。3,000 次查询的中位数为 **4.076 毫秒**，95% 在 **6.907 毫秒**内完成。计时涵盖应用内部调度、搜索和首屏绘制。输入法选词、屏幕刷新和打开文件用时另计。

| 测量范围 | 次数 | 中位数 | P95 | P99 | 最慢一次 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 输入到首屏，所有词 | 3000 | 4.076 ms | 6.907 ms | 9.485 ms | 21.947 ms |
| 输入到首屏，两个及以上字符 | 2976 | 4.055 ms | 6.780 ms | 9.051 ms | 14.363 ms |
| 内存查询，所有词 | 3000 | 1.383 ms | 3.150 ms | 5.925 ms | 13.096 ms |
| 内存查询，两个及以上字符 | 2976 | 1.371 ms | 3.100 ms | 4.023 ms | 8.093 ms |

每种测量独立进行三轮。每轮随机排列查询，先预热 100 次，再测 1,000 次。每轮有 992 个常规词和 8 个单字符，含中文、大小写、重音字符、数字和零命中。表中的所有词包含单字符样本。每个分位数都用合并后的样本升序排列，按向上取整的名次取值。内存查询只计 `sf::search` 调用，两行指标不能相加。

![季度报告、报告和报的命中数量与首屏时间](images/1.0-query-times.svg)

## 把同一个查询交给 GNU find

在同一台机器上，对同一棵目录树查找文件名中含「季度报告」的条目，三次均命中 38,833 项。表中各次耗时的单位为毫秒。

| 计时内容 | 第一次 | 第二次 | 第三次 | 中位数 |
| --- | ---: | ---: | ---: | ---: |
| GNU find 每次启动、遍历并将全部路径输出到管道 | 1,122.931 | 1,121.550 | 1,153.059 | 1,122.931 |
| SlothFind 在已建索引的窗口提交查询并绘制首屏 | 3.715 | 4.001 | 3.646 | 3.715 |
| SlothFind 在内存中取出排序后的匹配行号 | 0.806 | 0.841 | 0.785 | 0.806 |

`find` 无需提前建立索引，预热遍历一次后计时三次。树懒查找的三次取自上面的三轮混合查询，首次扫描开销单列。两者的准备工作、输出量和计时终点不同，表格用于说明重复遍历和复用索引的取舍。单次临时查找时，直接遍历可能更省时。没有在这台机器上对 FSearch、Everything 或系统搜索做速度排名。

## 环境和校验

- GitHub Actions 的 x86-64 虚拟机，Intel Xeon Platinum 8573C，进程可用 4 个逻辑处理器。Debian 10.13 容器，GCC 8.3 Release，Qt 5.11.3，Xvfb 1600 × 1000，GNU findutils 4.6.0.225-235f。构建与测速阶段使用相同的工具链镜像。
- 用 [make-corpus.py](../tools/make-corpus.py) 创建 95 万个空文件和 5 万个目录，种子为 42。独立计算有序路径、各查询的命中数量和完整行序摘要。测试程序逐项检查，任意一项不一致或首屏超时即失败。`find` 单独核对命中数量。
- [首屏基准](../tools/bench-first-frame.cpp)使用应用实际的主窗口、搜索框和结果模型。[绘制计时](../tools/bench-window.h)在 Qt 绘制返回时结束，完整行序在计时结束后核验。GUI 常驻时复用索引。`slothfind-cli --root` 会自行扫描，不适用上面的首屏时间。
- 本次覆盖合成目录中的名称查询。机械硬盘冷启动、UOS 20 实机、DDE 合成器、复杂路径表达式和频繁改名时的体验需另测。单次扫描时间也不能用于估算其他磁盘的速度。

## 复测步骤

使用独立测试环境，在仓库根目录执行。需要 CMake、Python 3.7 以上、Qt 5、D-Bus、Xvfb 和[构建依赖](DEVELOPMENT.md)。请预留至少 100 万个可用 inode 和足够的 inotify 监听额度。下列命令会新建临时目录，保留样本和日志。

```sh
set -eu
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --target slothfind-frame-bench -- -j3
cmake --build build --target slothfind-scan-bench -- -j3
work=$(mktemp -d)
export LC_ALL=C.UTF-8 XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache"
python3 tools/make-corpus.py "$work/tree" "$work/manifest.json" --groups 1000 --seed 42
python3 - "$work/tree" <<'PY'
import subprocess, sys, time
for i in range(4):
    t = time.perf_counter()
    paths = subprocess.check_output(['find', sys.argv[1], '-mindepth', '1',
                                     '-name', '*季度报告*', '-print0'])
    elapsed = (time.perf_counter() - t) * 1000
    if i:
        print('find', round(elapsed, 3), 'ms', paths.count(b'\0'), 'hits')
PY
dbus-run-session -- xvfb-run -a -s '-screen 0 1600x1000x24' \
    build/slothfind-scan-bench "$work/tree" 1000000 visible
for mode in engine desktop
do
    dbus-run-session -- xvfb-run -a -s '-screen 0 1600x1000x24' \
        build/slothfind-frame-bench "$mode" "$work/tree" "$work/manifest.json" 3 > "$work/$mode.jsonl"
    python3 tools/check-results.py "$work/manifest.json" "$work/$mode.jsonl" --rounds 3
done
python3 - "$work" <<'PY'
import json, math, pathlib, sys
for mode in ('engine', 'desktop'):
    lines = (pathlib.Path(sys.argv[1]) / (mode + '.jsonl')).read_text().splitlines()
    data = sorted(json.loads(line)['us'] for line in lines)
    assert len(data) == 3000
    print(mode, 'ms', [data[math.ceil(len(data) * q) - 1] / 1000 for q in (.5, .95, .99, 1)])
PY
```

相同种子在不同 Python 版本生成的词条可能有差异。比较两版时应共用同一次生成的目录树和清单，使用互相独立的应用配置与缓存。
