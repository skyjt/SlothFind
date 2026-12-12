# SlothFind dev9 百万项结果表验证

测试使用 Qt 5.11 的 X11 主窗口。95 万个文件与 5 万个目录采用 dev8 的固定名称语料，另给文件分配稀疏大小和修改时间，刻意保留同值。独立 Python 程序读取磁盘属性，对四个字段的升序、降序分别生成完整顺序的 SHA-256。每次点击从鼠标按下前计时，到 Qt 完成本次正确列表的首次绘制，再核对全部行号与表头箭头。连续点击父目录、大小、修改时间时只验收最后一次请求。[语料生成器](../tools/make-corpus.py) · [结果表基准](../tools/bench-list.cpp)

从仓库根目录运行。请使用可容纳一百万个目录项的本地文件系统和普通用户。下面的命令把配置、索引和样本放在临时目录。

~~~sh
list_dir=$(mktemp -d)
export XDG_CONFIG_HOME="$list_dir/config" XDG_CACHE_HOME="$list_dir/cache"
python3 tools/make-corpus.py "$list_dir/tree" "$list_dir/manifest.json" --list-orders
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --target slothfind-list-bench -j 4
dbus-run-session -- xvfb-run -a build/slothfind-list-bench "$list_dir/tree" "$list_dir/manifest.json" 100 30 --live-selection --idle > "$list_dir/list.jsonl"
python3 tools/check-list-results.py "$list_dir/manifest.json" "$list_dir/list.jsonl"
~~~

每轮依次测四列的首次切换、反向与再次切回，另测一次快速连点。另做 100 次全选，通过实际的 Ctrl+C 打开确认框，按 Esc 取消，核对选中计数和原剪贴板。滚动按单调时钟每秒驱动 60 次，以实际绘制的相邻帧计算间隔。独立的 4 毫秒 GUI 定时器记录最长回调间隔，真值摘要计算放在计时区外。

大结果集按已有的名称行号恢复平局顺序，再按大小、时间或父目录排序。密集结果按整数键逐字节稳定分配，父目录先按显示路径排出名次。重复点同一表头时反转不同值的分组，组内保持名称顺序，未知大小始终排在末尾。切换其他排序时缓存上一份行序，连续点击会取消过期请求。小结果和无名称预序的索引沿用原比较器。[排序实现](../src/core/resultsort.cpp)

全选后的文件操作先按选区计算数量。点取消保留原剪贴板。确认后，后台按每批 128 项重新核验身份、权限和路径，并按当前结果顺序准备文件引用或路径文本。大批量准备中仍可取消，选择、查询或剪贴板变化时旧任务停止。[文件操作](../src/desktop/actions.cpp)

排序按同一份索引中的目录项恢复多选。实时变化会核对原始路径、对象身份和监听到的事件。原地保存后的文件按新的大小或时间找到所在行，删除后重建、改名覆盖的同名项撤销旧选择。大结果集在后台按名称顺序合并两次索引，窗口只恢复仍在结果里的选区。百万项全选时，新加入的文件不会自动加入旧选区。[结果表](../src/ui/resultview.cpp) · [交互回归](../tests/desktop_test.cpp)

`--live-selection` 在样本根中临时新建并移除一个文件，核对全选和排序后这一新项未被选中。`--idle` 启用托盘与快捷键，在完整操作序列之后将窗口和隐藏后台分别静置 60 秒，读取进程 PSS。稀疏文件大小、文件与目录修改时间都由固定规则生成，同一目录树分布的真值可重复计算。[验收数据核验器](../tools/check-list-results.py)

## 云端实测

环境为 Debian 10 amd64、GCC 8.3、glibc 2.28、Qt 5.11.3、SQLite 3.27.2。通用 x86-64 Release 构建运行在 AMD EPYC 9V74 上，CPU 配额相当于 4 核，窗口使用 X11/Xvfb。列排序均在索引就绪后测量。首次指从其他列切过来，反向指再点一次同列，再点回指恢复刚才的方向。表内单位为毫秒。dev8 是同机同树的两次观测范围，dev9 的每个单元格为 100 次实测的 P95。

| 字段 | dev8 首次切列，两次范围 | dev9 首次切列 | dev9 反向 | dev9 再点回 |
| --- | ---: | ---: | ---: | ---: |
| 名称 | 2653.61–2978.47 | 25.80 | 80.48 | 10.37 |
| 父目录 | 1251.35–1695.33 | 171.82 | 120.32 | 10.89 |
| 大小 | 592.59–761.48 | 60.81 | 47.38 | 10.13 |
| 修改时间 | 641.43–836.49 | 57.23 | 45.67 | 11.01 |

四列合计 1,200 次常规排序，另有 100 次连续点击和一次全选后的排序，1,301 次的完整行序均与真值一致。连续点击至最后一次请求正确画出的 P95 为 53.59 毫秒。

- **全选和取消。** dev8 在百万项上按 Ctrl+C 到确认框可取消的一次观测为 572.78 毫秒。dev9 重复 100 次，首次 8.81 毫秒，P95 为 4.51 毫秒。每次取消都保留原剪贴板和选区。另用 10,010 项确认后取消，以及两个不相邻选区的 280 个文件，核对桌面实际取得的文件引用和顺序。
- **动态选区。** 全选并排序后创建一个文件，96.22 毫秒后窗口显示 1,000,001 项，原有 1,000,000 项保持选中。删除新项后，92.99 毫秒恢复百万项。另用多个目录下的同名报告验证原地变更大小、修改时间和原子替换，逐次核对选中的路径。
- **滚动和内存。** 按 60 Hz 连续滚动 30 秒，绘出 1,798 帧，帧间隔 P95 为 18.14 毫秒。两次间隔超过 50 毫秒，最长 56.45 毫秒，末行可达。上述操作期间 GUI 的 4 毫秒定时器最长回调间隔为 78.65 毫秒。完成全部操作后窗口和隐藏后台各静置 60 秒，全客户端 PSS 分别为 192.5 和 191.9 MiB，均在 200 MiB 以内。

同一棵百万项树又跑了五轮千词回归。引擎和桌面合计 10,000 次测量，命中与顺序全部正确。各轮 992 个常规词的引擎 P95 为 5.04–5.91 毫秒，从输入提交到正确首屏绘出的 P95 为 8.91–10.71 毫秒。另外保持搜索词不变，各做 100 次新建、改名和删除，文件操作成功到列表出现正确结果的 P95 依次为 42.74、42.67、43.38 毫秒。

## 兼容性与离线升级

8 组 CTest 全部通过，包含 X11 全局快捷键与托盘、实时索引和跨应用拖动复制。另在 X11 窗口复测了四列的手调宽度，排序、窗口缩放、隐藏唤起和重启后保持原值。150% 缩放下复测通过。两个禁网的干净 Debian 10 amd64 容器分别完成 dev9 新装、dev8 升级，核对了既有快捷键、主题、索引范围、四列宽度、原样本和未变化的 SQLite 库。退出期间改名后再次启动也能得到新名称。开发包的运行依赖与 dev8 一致。GUI 与 CLI 的最高 ABI 版本符号为 GLIBC_2.14、GLIBCXX_3.4.14、CXXABI_1.3.9 和 Qt_5.11。UOS 20 amd64 和实际 DDE 会话按计划留到功能完善后验收。

[amd64 开发包](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev9_amd64.deb) · [安装包 SHA-256](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev9_amd64.deb.sha256)

## 复核归档数据

归档含固定语料真值、dev8 对照和 dev9 逐次测量、各轮摘要、构建信息、桌面回归与离线升级日志。下面的命令从归档重新核对所有排序和查询，无需生成百万个文件。[下载原始数据](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind-dev9-benchmark.tar.gz)

请先将上文的原始数据归档下载到仓库根目录。

~~~sh
results_dir=$(mktemp -d)
tar -xzf slothfind-dev9-benchmark.tar.gz -C "$results_dir"
python3 tools/check-list-results.py "$results_dir/manifest.json" "$results_dir/dev8-list.jsonl" --baseline --rounds 2
python3 tools/check-list-results.py "$results_dir/manifest.json" "$results_dir/dev9-list.jsonl"
python3 tools/check-results.py "$results_dir/manifest.json" "$results_dir/dev9-engine.jsonl" --enforce
python3 tools/check-results.py "$results_dir/manifest.json" "$results_dir/dev9-desktop.jsonl" --enforce
~~~
