<p align="center">
  <img src="docs/images/slothfind-header.svg" width="960" alt="SlothFind · 树懒查找，Linux 文件搜索">
</p>

<p align="center">
  <a href="https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb"><img src="docs/images/download.svg" width="130" alt="下载 1.0.0 正式版（amd64 .deb）"></a>&nbsp;&nbsp;<a href="https://github.com/skyjt/SlothFind/releases/download/v1.0.0/SlothFind-1.0.0-amd64.zip"><img src="docs/images/bundle.svg" width="108" alt="下载含安装包、指南和样本的 ZIP"></a><br>
  <a href="https://github.com/skyjt/SlothFind/releases/tag/v1.0.0">1.0.0 (amd64)</a>&ensp;·&ensp;<a href="https://github.com/skyjt/SlothFind/blob/v1.0.0/docs/QUICKSTART.md">使用指南</a>&ensp;·&ensp;<a href="https://github.com/skyjt/SlothFind/issues">反馈</a>
</p>

**树懒查找**（SlothFind）在 Linux 上按名称查找本机的文件和文件夹。选好目录就能搜，第一次也不用等索引建完。扫描主目录时，桌面、文档和下载优先。

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/1.0-main-dark.png">
  <img src="docs/images/1.0-main.png" width="960" alt="搜索「报告」，两份同名的季度报告分属研发部和财务部。已选中财务部的文件。">
</picture>

图里两份 `季度报告.txt` 连大小都一样，看「父目录」就能分清。<kbd>Enter</kbd> 打开文件，<kbd>Ctrl+Enter</kbd> 打开所在目录。

往网页里拖附件时，哪怕屏幕外还有选中的文件，也只会拖出鼠标下的这一份。要批量上传，按住 <kbd>Ctrl</kbd> 从选中的行拖出。

## 搜索语法

搜 `报告 pdf`，连「PDF 转换报告.docx」也会出现。只要 PDF 文件，就搜 `报告 ext:pdf`。

| 输入 | 匹配条件 |
| :--- | :--- |
| `季度 报告` | 两词顺序不限 |
| `报告 !草稿` | 排除草稿 |
| `"年度 报告"` | 连空格也匹配 |
| `path:财务部` | 路径含财务部 |
| `dm:today` | 今天修改过 |

要找今天改过的 Excel 表格，可以把日期和扩展名写在一起，搜 `dm:today ext:xlsx`。按 <kbd>F1</kbd> 查看更多写法。

搜索只用文件名、路径和文件属性，不读正文。索引保存在本机，默认不记录搜索历史。

## 在 100 万项里搜「报」

搜「报」能找到近 20 万项。再打一个「告」，结果少了近 8 万项，首屏也快了约 3 毫秒。

![每个词测三次，取中位数。「报」命中 194,878 项，首屏耗时 8.242 毫秒。「报告」116,704 项，4.905 毫秒。「季度报告」38,833 项，3.715 毫秒。](docs/images/1.0-query-times.svg)

测试在 Debian 10 上进行，样本里有 95 万个空文件和 5 万个目录。图中每个词测三次，取中位数。

- **日常搜索**　索引建好后测了 3,000 次。从提交搜索词到画完第一屏，中位数为 **4.08 毫秒**，95% 在 **6.91 毫秒**内完成。
- **首次扫描**　从打开窗口到显示「实时监听」，这次用了 **5.615 秒**。测试前系统已缓存目录信息，机械硬盘冷启动可能慢得多。

[测试环境、原始数据和复测方法](docs/PERFORMANCE.md)

<details>
<summary>与 FSearch、Everything 等工具的区别</summary>

打字筛选、点表头排序、回车打开，操作和 Windows 上的 [Everything](https://www.voidtools.com/) 一样。树懒查找只在当前用户选定的本地目录里建索引。

[FSearch 0.3](https://github.com/cboxdoerfer/fsearch/releases/tag/0.3) 也支持实时监听，还能按目录安排重扫。树懒查找在启动时优先检查常用目录，核对过的结果会分批显示。这次没有测 FSearch 的速度。

临时查一个目录，`find` 省去了建索引的时间。同样查「季度报告」，GNU `find` 遍历目录、输出全部 38,833 条路径用了 1.123 秒。树懒查找用现成的索引画出第一屏用了 3.715 毫秒。这里都取三次测量的中位数，计时终点不同。

`locate` 能否查到刚存的文件，取决于数据库上次更新的时间。树懒查找运行时会监听目录变化，按 <kbd>Ctrl+W</kbd> 隐藏窗口后仍会更新。

</details>

## 安装

1.0.0 使用系统自带的 Qt 5。已在 Debian 10 上验证，统信 UOS 20 的 DDE 桌面尚未实测。

下载 [DEB 安装包（amd64，492 KiB）](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb) 和[校验文件](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb.sha256)，[核对 SHA-256](https://github.com/skyjt/SlothFind/blob/v1.0.0/docs/QUICKSTART.md#安装或升级) 后双击安装。升级前按 <kbd>Ctrl+Q</kbd> 退出旧版，索引可以保留。

[1.0.1 Beta 1](https://github.com/skyjt/SlothFind/releases/tag/v1.0.1-beta.1) 把标题栏和菜单合在了一行。[浅色截图](docs/images/1.0.1-beta.1-window.png) · [深色截图](docs/images/1.0.1-beta.1-window-dark.png) · [兼容模式](docs/QUICKSTART.md#窗口标题栏)

首次启动时可以直接输入目录路径。如果主目录里的「资料」指向另一块硬盘上的 `/mnt/data`，请单独添加 `/mnt/data`。扫描不会跟随软链接，也不会进入子挂载点。

<details>
<summary>索引范围和默认排除项</summary>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/1.0-scope-dark.png">
    <img src="docs/images/1.0-scope.png" width="540" alt="首次启动可输入目录路径，每个包含目录有独立的隐藏目录开关。">
  </picture>
</p>

每一行都有独立的「包含隐藏目录」开关，默认开启。按 <kbd>Ctrl+P</kbd> 进入「索引范围」，可以逐项取消对 `~/.cache`、`.git`、`node_modules` 等目录的排除。恢复 `~/.cache` 后，扫描主目录时会把它放在最后。

</details>

<details>
<summary>常用快捷键</summary>

- <kbd>Win+空格</kbd> 在 X11 下唤起窗口。Wayland 下可把系统快捷键绑定到 `slothfind --show`。
- <kbd>Ctrl+C</kbd> 复制文件，<kbd>Ctrl+Shift+C</kbd> 复制完整路径。
- 按住 <kbd>Shift</kbd> 滚动滚轮，横向查看长文件名。拖动表头可以换列顺序。
- <kbd>Ctrl+W</kbd> 隐藏窗口，后台继续监听文件变化。

</details>

<details>
<summary>命令行示例</summary>

解压[完整包](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/SlothFind-1.0.0-amd64.zip)，在 `SlothFind` 目录运行下面的命令，会找到[两份同名的报告](docs/images/1.0-example.png)。

```sh
slothfind-cli --root ./样本 '季度 报告 !草稿'
```

命令行和窗口共用查询语法。命令行每次都要扫描指定目录，耗时另计。

</details>

---

[构建](docs/DEVELOPMENT.md) · [项目准则](docs/DEVELOPMENT.md#项目准则) · [验证记录](docs/1.0.0.md) · [Beta 17](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.17)
