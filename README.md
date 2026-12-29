<p align="center">
  <img src="docs/images/slothfind-header.svg" width="960" alt="SlothFind · 树懒查找，Linux 文件搜索">
</p>

<p align="center">
  <a href="https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb"><img src="docs/images/download.svg" width="150" alt="下载 1.0.0 正式版（amd64 .deb）"></a>&nbsp;&nbsp;<a href="https://github.com/skyjt/SlothFind/releases/download/v1.0.0/SlothFind-1.0.0-amd64.zip"><img src="docs/images/bundle.svg" width="116" alt="下载含安装包、指南和样本的 ZIP"></a><br>
  <a href="https://github.com/skyjt/SlothFind/releases/tag/v1.0.0">1.0.0 正式版</a>　·　<a href="docs/QUICKSTART.md">使用指南</a>　·　<a href="https://github.com/skyjt/SlothFind/issues">反馈问题</a>
</p>

**树懒查找**（SlothFind）是 Linux 上的文件名搜索工具。第一次扫描主目录，桌面、文档和下载会排在前面。要找的文件一出现就能打开，剩下的目录在后台继续扫。

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/1.0-main-dark.png">
  <img src="docs/images/1.0-main.png" width="960" alt="搜索「报告」，两份同名的季度报告分属研发部和财务部。已选中财务部的文件。">
</picture>

图里有两份 `季度报告.txt`，连大小都一样。看「父目录」就能分清哪份是财务部的。按 <kbd>Enter</kbd> 打开文件，按 <kbd>Ctrl</kbd> + <kbd>Enter</kbd> 在文件管理器里定位。

往网页上传附件，直接拖过去就行。即使列表里还选着别的文件，也只会拖出鼠标下的那一份。要一起传，按住 <kbd>Ctrl</kbd> 从选中的行拖出。

## 搜索语法

搜 `报告 pdf`，连「PDF 转换报告.docx」也会出现。只想看 PDF 文件，用 `报告 ext:pdf`。

| 输入 | 匹配条件 |
| :--- | :--- |
| `季度 报告` | 两个词都有，顺序不限 |
| `报告 !草稿` | 含「报告」，不含「草稿」 |
| `"年度 报告"` | 中间的空格也要匹配 |
| `path:财务部` | 路径里有「财务部」 |
| `dm:today` | 今天修改过 |

这些条件可以一起用。比如 `dm:today ext:xlsx` 能找到今天改过的 Excel 表格。按 <kbd>F1</kbd> 查看更多写法。

搜索只用文件名、路径和文件属性，不读正文。索引保存在本机，默认不记录搜索历史。

## 在 100 万项里搜「报」

「报」一个字就匹配了将近 20 万项。补成「报告」，结果少了近 8 万项，第一屏也早了约 3 毫秒。

![每个词测三次，取中位数。「报」命中 194,878 项，首屏耗时 8.242 毫秒。「报告」116,704 项，4.905 毫秒。「季度报告」38,833 项，3.715 毫秒。](docs/images/1.0-query-times.svg)

在 Debian 10 下生成 95 万个空文件和 5 万个目录。图中每个词测三次，取中位数。

- **日常搜索**　索引建好后测了 3,000 次。从提交搜索词到画完第一屏，中位数为 **4.08 毫秒**，95% 在 **6.91 毫秒**内完成。
- **首次建索引**　从打开窗口到显示「实时监听」，这次用了 **5.615 秒**。测试前系统已缓存目录信息，机械硬盘冷启动可能慢得多。

[测试环境、原始数据和复测方法](docs/PERFORMANCE.md)

<details>
<summary>与其他搜索工具的区别</summary>

从 Windows 的 [Everything](https://www.voidtools.com/) 换过来，输入即筛选、点表头排序、回车打开，这些操作都一样。树懒查找只在当前用户选定的本地目录里建索引。

[FSearch 0.3](https://github.com/cboxdoerfer/fsearch/releases/tag/0.3) 也支持实时监听，还能按目录安排重扫。树懒查找在启动时优先检查常用目录，核对过的结果会分批显示。这里没有做两者的速度对比。

临时查一次，`find` 不用建索引。同样查「季度报告」，GNU `find` 遍历目录、输出全部 38,833 条路径用了 1.123 秒。树懒查找用现成的索引画出第一屏用了 3.715 毫秒。两项都是三次测量的中位数，计时终点不同。

`locate` 能否查到刚存的文件，取决于数据库上次更新的时间。树懒查找运行时会监听目录变化，按 <kbd>Ctrl</kbd> + <kbd>W</kbd> 隐藏窗口后仍会更新。

</details>

## 安装

[1.0.0 安装包](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb)（amd64，492 KiB）使用系统的 Qt 5。已在 Debian 10 上验证，统信 UOS 20 的 DDE 桌面还没做实机验证。

把安装包和[校验文件](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb.sha256)放在同一个目录，运行 `sha256sum -c slothfind_1.0.0_amd64.deb.sha256`。校验通过后双击安装。升级前先按 <kbd>Ctrl</kbd> + <kbd>Q</kbd> 退出旧版，索引可以保留。

第一次打开时，可以直接输入[要搜索的目录](docs/images/1.0-scope.png)。如果主目录下的「资料」是指向 `/mnt/data` 的软链接，请单独添加 `/mnt/data`。扫描不会跟随软链接，也不会跨过子挂载点。

<details>
<summary>目录设置和快捷键</summary>

- 按 <kbd>Ctrl</kbd> + <kbd>P</kbd> 打开「索引范围」。每个目录都能单独开关「包含隐藏目录」，默认开启。`~/.cache`、`.git`、`node_modules` 等默认排除项可逐项恢复。
- 在 X11 下按 <kbd>Win</kbd> + <kbd>空格</kbd> 唤起窗口。Wayland 下可把系统快捷键绑定到 `slothfind --show`。
- <kbd>Ctrl</kbd> + <kbd>C</kbd> 复制文件，<kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>C</kbd> 复制完整路径。
- 按住 <kbd>Shift</kbd> 滚动滚轮，横向查看长文件名。拖动表头可以换列顺序。

</details>

<details>
<summary>命令行示例</summary>

解压[完整包](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/SlothFind-1.0.0-amd64.zip)，在 `SlothFind` 目录运行下面的命令，会找到[两份同名的报告](docs/images/1.0-example.png)。

```sh
slothfind-cli --root ./样本 '季度 报告 !草稿'
```

命令行和窗口共用查询语法。命令行每次都要扫描指定目录，不能套用上面的首屏时间。

</details>

---

[构建与开发](docs/DEVELOPMENT.md) · [项目准则](docs/DEVELOPMENT.md#项目准则) · [验证记录](docs/1.0.0.md) · [回退到 Beta 17](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.17)
