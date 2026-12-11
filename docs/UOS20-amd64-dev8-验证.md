# SlothFind dev8 桌面搜索验证

新基准复用 Qt 5 主窗口和结果表格。在 X11 会话向搜索框提交输入法文本，从提交前计时，到该次请求的正确结果视口或零命中提示完成绘制、Qt 窗口返回本次 UpdateRequest 为止。每次计时后比较全部有序行号的 SHA-256。引擎模式单独运行，同样计入解析、匹配和默认排序。[首屏基准](../tools/bench-first-frame.cpp)

原规格提及的配套千词数据文件未随附件提供。可重复生成的参考树使用 seed 42、95 万个真实文件、5 万个目录。固定查询有 992 个常规词和 8 个单码点词，覆盖中文、扩展名、数字、大小写折叠、高命中和零结果。独立 Python 程序以原始名称、父路径和规范化折叠名排序，计算整个有序路径序列与各查询有序命中的摘要。桌面和引擎开始计量前都核对全部有序路径。固定查询没有使用整条结果缓存。[样本生成器](../tools/make-corpus.py)

~~~sh
python3 tools/make-corpus.py "$tree" "$manifest"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --target slothfind-frame-bench -j 4
QT_QPA_PLATFORM=offscreen build/slothfind-frame-bench engine "$tree" "$manifest"
dbus-run-session -- xvfb-run -a build/slothfind-frame-bench desktop "$tree" "$manifest"
~~~

tree 和 manifest 指向尚未创建的位置，manifest 在树外。配置和缓存使用隔离的 XDG 目录。默认执行 5 轮，每轮先预热 100 次，再以固定种子打乱全部 1,000 条查询。每个样本输出 JSONL，查询编号 0–991 参与常规 P95 计分。超时或命中顺序不同会输出失败样本并以非零状态结束。

## 连续输入与打开文件

真实 X11 窗口复现了 dev7 的一个时序问题。提交“年度报告”后立即按 ↓ 和 Enter，若结果尚在计算，列表最终会选中首行，但桌面没有收到打开请求。dev8 在同一查询内保留这次打开意图，结果到达后选中首行，再走现有的文件身份和权限核验。继续输入、粘贴其他查询、移开焦点或隐藏窗口会撤销待执行的操作。单独在搜索框按 Enter 仍沿用已有的选中首行行为。

回归测试用 Qt 的文件 URL 处理器记录实际送出的文件。先搜索“报告”，再通过输入法事件提交“年度报告”并立即按 ↓、Enter，收到一次 B-年度报告.txt。另一次在退格及按键后立即粘贴“终稿”，最终显示 C-终稿.txt，期间没有发出新的打开请求。X11 也复测了拖动后的手调列宽和普通桌面文件操作。[交互回归](../tests/desktop_test.cpp)
