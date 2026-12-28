# SlothFind 1.0 Beta 13 · 拖出文件

[下载 Beta 13](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.13) · [使用指南](QUICKSTART.md) · [回退到 Beta 12](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.12)

**直接拖动只带鼠标按下的那一项。** 批量拖出时，先在列表左下角核对已选数量，按住 Ctrl 从高亮行开始拖动。Ctrl 单击仍可增减选择。松开 Ctrl 后再开始一次普通拖动，仍然只带一项。要取消已开始的拖动，按 Esc。

## 复现经过

在 Beta 12 全选 32 个样本后，从第一行直接拖到另一个程序。接收端拿到了 32 个不同的路径，包含滚出窗口的文件。此前的测试目录只有一个文件，接收端也只取了 URL 列表的第一项。[旧版复现记录](https://github.com/skyjt/SlothFind/actions/runs/52277626527)

Qt 5 在已经选中的行按下鼠标时，会保留原有多选。旧版起拖时读取了整个选区。现在按下左键就记录起点，重排后仍跟踪该条目。普通拖动明确只准备它的文件引用。批量拖动要求从已选项按住 Ctrl 起拖，并核对选区没有变化。

每次按下都有独立编号。后台准备完成时核对编号、按键和目标。松手、重新按下、模型重置或目标失效会阻止迟到任务交出文件。拖放仍然只允许复制。超过 1 万项或路径数据超过 8 MiB 时，确认后需要保持选区不变，按住 Ctrl 再拖一次。

## 验证

| 操作 | Beta 13 接收结果 |
| --- | --- |
| 全选 32 项，直接拖第一行 | 只有第一项 |
| 全选 32 项，按住 Ctrl 从第一行拖出 | 全部 32 项 |
| Ctrl 单击取消第二项，按住 Ctrl 从第一行拖出 | 31 项，未包含第二项 |
| 下一次普通拖动 | 只有第一项 |
| 拖至目标上方后按 Esc | 没有文件 |

[跨进程测试](../tests/drop_x11.py)在 Debian 10 amd64、Qt 5.11.3、Xvfb 和 Openbox 中运行。独立接收窗口逐项核对 `text/uri-list` 和 `x-special/gnome-copied-files` 中的路径与顺序。[桌面测试](../tests/desktop_test.cpp)另检查换列后从中间行起拖、Ctrl 单击、重新按下、目录校验和模型重置。[自动测试运行记录](https://github.com/skyjt/SlothFind/actions/runs/52278892119)

[浏览器测试](../tests/drop_web_x11.py)在 Ubuntu 24.04 的 Xvfb 会话中用 Chrome 158 打开本地 HTML 页面。每次先选中 `a.txt`、`b.txt` 和 `c.txt`，再从第一行拖动。网页读取 `DataTransfer.files`，三次分别收到 `a.txt`、`a.txt, b.txt, c.txt`、`a.txt`。页面不提交文件，不涉及真实用户资料。

可在装有 Chrome、Openbox、xdotool 和 Xvfb 的测试机上另行运行浏览器用例。

```sh
dbus-run-session -- xvfb-run -a -s '-screen 0 1920x1080x24' python3 tests/drop_web_x11.py build/slothfind google-chrome
```

以上测试复现了一种多传路径，无法反推过去某次操作的实际选择或服务器收件记录。UOS 20、DDE、其他浏览器和具体业务网站未实测。拖动文件夹时只交出该文件夹，是否展开内容由接收方决定。
