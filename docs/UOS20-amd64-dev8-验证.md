# SlothFind dev8 桌面搜索验证

新基准复用 Qt 5 主窗口和结果表格。在 X11 会话向搜索框提交输入法文本，从提交前计时，到该次请求的正确结果视口或零命中提示完成绘制、Qt 窗口返回本次 UpdateRequest 为止。每次计时后比较全部有序行号的 SHA-256。引擎模式单独运行，同样计入解析、匹配和默认排序。[首屏基准](../tools/bench-first-frame.cpp)

原规格提及的配套千词数据文件未随附件提供。可重复生成的参考树使用 seed 42、95 万个真实文件、5 万个目录。固定查询有 992 个常规词和 8 个单码点词，覆盖中文、扩展名、数字、大小写折叠、高命中和零结果。独立 Python 程序以原始名称、父路径和规范化折叠名排序，计算整个有序路径序列与各查询有序命中的摘要。桌面和引擎开始计量前都核对全部有序路径。固定查询没有使用整条结果缓存。[样本生成器](../tools/make-corpus.py)

~~~sh
bench_dir=$(mktemp -d)
tree="$bench_dir/tree"
manifest="$bench_dir/manifest.json"
export XDG_CONFIG_HOME="$bench_dir/config" XDG_CACHE_HOME="$bench_dir/cache" XDG_DATA_HOME="$bench_dir/data"
python3 tools/make-corpus.py "$tree" "$manifest"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --target slothfind-frame-bench -j 4
QT_QPA_PLATFORM=offscreen build/slothfind-frame-bench engine "$tree" "$manifest" > "$bench_dir/engine.jsonl"
dbus-run-session -- xvfb-run -a build/slothfind-frame-bench desktop "$tree" "$manifest" > "$bench_dir/desktop.jsonl"
python3 tools/check-results.py "$manifest" "$bench_dir/engine.jsonl" --enforce
python3 tools/check-results.py "$manifest" "$bench_dir/desktop.jsonl" --enforce
~~~

tree 和 manifest 指向尚未创建的位置，manifest 在树外。配置和缓存使用隔离的 XDG 目录。默认执行 5 轮，每轮先预热 100 次，再以固定种子打乱全部 1,000 条查询。每个样本输出 JSONL，查询编号 0–991 参与常规 P95 计分。超时或命中顺序不同会输出失败样本并以非零状态结束。

## 连续输入与打开文件

真实 X11 窗口复现了 dev7 的一个时序问题。提交“年度报告”后立即按 ↓ 和 Enter，若结果尚在计算，列表最终会选中首行，但桌面没有收到打开请求。dev8 在同一查询内保留这次打开意图，结果到达后选中首行，再走现有的文件身份和权限核验。继续输入、粘贴其他查询、移开焦点或隐藏窗口会撤销待执行的操作。单独在搜索框按 Enter 仍沿用已有的选中首行行为。

回归测试用 Qt 的文件 URL 处理器记录实际送出的文件。先搜索“报告”，再通过输入法事件提交“年度报告”并立即按 ↓、Enter，收到一次 B-年度报告.txt。另一次在退格及按键后立即粘贴“终稿”，最终显示 C-终稿.txt，期间没有发出新的打开请求。X11 也复测了拖动后的手调列宽和普通桌面文件操作。[交互回归](../tests/desktop_test.cpp)

## 百万项搜索与首屏

同一台云端 amd64 机器、同一棵真实目录树，以 Debian 10 的 Release 构建采样。dev7 首轮常规词的引擎 P95 为 408.76 ms，正确首屏 P95 为 452.12 ms。dev7 之前约 8 ms 的数据来自三个固定请求的合成基准。这里有更多文件名、不同的命中率，目录块在堆中的位置也不同。

| dev8 实测轮次 | 常规引擎 P95 | 常规正确首屏 P95 |
| --- | ---: | ---: |
| 1 | 4.96 ms | 9.19 ms |
| 2 | 5.20 ms | 10.50 ms |
| 3 | 4.81 ms | 9.06 ms |
| 4 | 4.96 ms | 8.91 ms |
| 5 | 4.97 ms | 8.87 ms |

每轮的 992 个常规词均按原分桶计入。其中引擎 P95 目标是 10 ms，正确首屏 P95 目标是 50 ms。两套基准的 10,000 个正式样本全部通过有序命中核验。最慢的一次常规首屏为 125.14 ms。另用直接文件系统遍历和 SQLite 对照完整桌面快照，100 万项的路径、类型、身份、大小和时间逐项一致。8 个单码点词单独计分，五轮的引擎 P95 为 20.15–23.16 ms，首屏为 24.98–30.35 ms。零结果和高命中查询也可从逐次记录独立复算。[分轮结果核验器](../tools/check-results.py)

dev8 在排序完成后把 Unicode 折叠名按结果的行顺序连续保存。每 256 行记录出现过的两码元和三码元片段。块内没有必要片段就跳过该块，其余候选均在单个名称边界内核对全文。amd64 使用基线指令集 SSE2，每次比较八个 UTF-16 候选位置。原始文件名字节与不同的显示拼写照常保留，粘贴、定位和同名替换继续通过文件身份核验。增量快照可复用旧区间的名称列，新加入的小批记录直接匹配。全量扫描的临时文本集中分配，大目录树在完成打包和 SQLite 全量对账后释放临时堆页。[名称列](../src/core/namecolumn.cpp) · [增量与快照测试](../tests/liveindex_test.cpp)

另在同一棵百万项树上运行 100 组快速按键。先提交较慢的路径通配查询，随后轮流用中文输入法提交、退格、剪贴板粘贴切换到唯一文件“独有验收”，立即按 ↓ 和 Enter。桌面文件 URL 处理器收到 100 次打开请求，逐次都指向预期的 PDF。观察新查询后的结果视口，画出旧查询非空结果的帧数为零。用户在打开前开始一段新的输入法预编辑也会撤销待执行动作。该入口可在带窗口管理器的 X11 会话中独立复测。

~~~sh
build/slothfind-frame-bench burst "$tree" "$manifest" d0000/远端季度报告-独有验收.pdf
~~~

## 内存与测量数据

两种目录分布都从空缓存开始，以普通用户显示全部结果、点击大小列排序、滚到末行。窗口和隐藏后台分别静置 60 秒后，直接读取整个客户端进程的 PSS。

| 目录分布 | 监听点 | 窗口 | 隐藏后台 |
| --- | ---: | ---: | ---: |
| 950,000 个文件，50,000 个目录 | 50,004 | 193.7 MiB | 193.7 MiB |
| 1,000,000 个文件，1,000 个目录 | 1,004 | 159.6 MiB | 159.6 MiB |

在第二棵树上另测隐藏、唤起和 F5 全量重查，1,001,000 项重新就绪。从进程启动到重查完成，每 50 毫秒采样的峰值为 221.5 MiB，低于 320 MiB 的峰值目标。

归档收录了独立真值摘要、dev7 的一轮基线、dev8 的五轮引擎与桌面逐次记录，以及内存、实时更新和快速按键结果。在仓库根目录运行以下命令，即可用归档数据复算每轮的百分位数并检查门槛。[原始测量数据](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind-dev8-benchmark.tar.gz)

请先将上文的原始数据归档下载到仓库根目录。

~~~sh
results_dir=$(mktemp -d)
tar -xzf slothfind-dev8-benchmark.tar.gz -C "$results_dir"
python3 tools/check-results.py "$results_dir/manifest.json" "$results_dir/dev8-engine.jsonl" --enforce
python3 tools/check-results.py "$results_dir/manifest.json" "$results_dir/dev8-desktop.jsonl" --enforce
~~~

## 实时索引、兼容性与安装

在 95 万文件、5 万目录的参考树中，保持“实时报告”查询不变，各做 100 次新建、改名和删除。文件操作成功到窗口显示正确结果的 P95 分别为 44.50、44.12、45.25 毫秒。整个过程无需按 F5。已有缓存时的额外一次重启，144 毫秒看到已核验的唯一命中，5.12 秒完成全树核验。

云端使用 AMD EPYC 9V74、通用 x86-64 Release 构建、GCC 8.3、Qt 5.11.3、glibc 2.28 和系统 SQLite 3.27.2。8 组 CTest 全部通过。单独的 X11 窗口也复测了手调列宽、连续输入及文件 URL 交付。Qt 处理器记录了送交桌面的文件，UOS 20 amd64 的真实 DDE 关联应用、输入法候选窗和办公磁盘的成绩留到功能完善后验收。

在两个禁网的干净 Debian 10 amd64 容器中，分别从本地介质新装 dev8 和由 dev7 升级。升级前后索引范围、深色主题、自定义快捷键、四列宽度配置和样本文件的 SHA-256 一致。用户未改动样本时原 SQLite 库的 SHA-256 也一致。退出期间改名，再启动后桌面缓存和 CLI 都使用新名称，第二进程成功唤起原实例。GUI 与 CLI 的最高 ELF 版本符号为 GLIBC_2.14、GLIBCXX_3.4.14、CXXABI_1.3.9 和 Qt_5.11。[amd64 开发包](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev8_amd64.deb) · [SHA-256](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev8_amd64.deb.sha256)
