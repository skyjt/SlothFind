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
