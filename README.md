<p align="center">
  <img src="docs/images/slothfind-header.svg" width="960" alt="SlothFind · 树懒查找，Linux 文件搜索">
</p>

<p align="center">
  <a href="https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb"><img align="middle" src="docs/images/download.svg" width="174" alt="下载 1.0.0 正式版（amd64 .deb）"></a>　 <a href="https://github.com/skyjt/SlothFind/releases/download/v1.0.0/SlothFind-1.0.0-amd64.zip">完整包</a>　·　<a href="docs/QUICKSTART.md">使用指南</a>　·　<a href="https://github.com/skyjt/SlothFind/releases/tag/v1.0.0">发布记录</a>
</p>

树懒查找是个用 Qt 5 写的 Linux 文件名搜索工具。用过 [Everything](https://www.voidtools.com/) 的话，操作应该很熟悉。打几个字，按 <kbd>Enter</kbd> 打开文件，按 <kbd>Ctrl</kbd> + <kbd>Enter</kbd> 打开它所在的文件夹。

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/1.0-main-dark.png">
  <img src="docs/images/1.0-main.png" width="960" alt="搜索「报告」，两份同名的季度报告分属研发部和财务部。已选中财务部的文件。">
</picture>

第一次扫主目录时，树懒会先翻桌面、文档和下载。**要找的文件一出现，就可以拖走了。** 剩下的目录，它接着扫。

普通拖动只带走鼠标下的那一项。哪怕刚才全选过，往网页上拖的也只有这一个。要传好几份，按住 <kbd>Ctrl</kbd> 再拖。

## 搜索框里能写什么

`报告 pdf` 会搜到「PDF 转换报告.docx」。如果只想找 PDF 文件，写 `报告 ext:pdf`。

| 输入 | 查找 |
| --- | --- |
| `季度 报告 !草稿` | 名字里有「季度」和「报告」，去掉草稿 |
| `path:财务部 报告` | 财务部目录里的报告 |
| `dm:today ext:xlsx` | 今天改过的 Excel 表格 |
| `"年度 报告"` | 连中间的空格也要匹配 |

按 <kbd>F1</kbd> 看更多写法。搜索只用文件名、路径和属性，不读正文。索引存在本机，默认不记搜索历史。

## 一百万项，搜一个「报」

一个字能匹配近 20 万项。再打一个「告」，少了近 8 万项，首屏也快了 3 毫秒。

![首屏耗时中位数。「报」命中 194,878 项，8.242 毫秒。「报告」命中 116,704 项，4.905 毫秒。「季度报告」命中 38,833 项，3.715 毫秒。](docs/images/1.0-query-times.svg)

这次用 95 万个文件、5 万个目录，在 Debian 10 上跑了 3,000 次查询。索引就绪后，从提交关键词到画完第一屏，中位数是 **4.08 毫秒**，95% 在 **6.91 毫秒**内完成。

首次扫完这批文件用了 **5.615 秒**。测试机的文件系统缓存是热的，机械硬盘刚开机时可能慢得多。[查看测试环境和逐轮数据](docs/PERFORMANCE.md)

<details>
<summary>和 find、locate、FSearch 相比呢？</summary>

同一批文件，查「季度报告」都能找到 38,833 项。GNU `find` 走完目录并输出全部路径，中位数为 1.123 秒。树懒查找复用索引，3.715 毫秒就画出了第一屏。两边计时的终点不同。

只查一次，`find` 省去了建库时间。用 `locate` 查刚保存的文件，得看数据库上次什么时候更新。树懒查找在后台监听变化，适合一边整理文件、一边改词查找。

[FSearch 0.3](https://github.com/cboxdoerfer/fsearch/releases/tag/0.3) 也支持实时监听，还能给不同的盘安排不同的重扫周期。树懒查找优先扫常用目录，核对完一批就显示一批。上面的测试没有拿 FSearch 做速度对比。

</details>

## 安装

[下载 amd64 安装包](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb) · [SHA-256](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/slothfind_1.0.0_amd64.deb.sha256) · [带样本的完整包](https://github.com/skyjt/SlothFind/releases/download/v1.0.0/SlothFind-1.0.0-amd64.zip)

安装包用系统的 Qt 5，已在 Debian 10 amd64 上验证。统信 UOS 20 的 DDE 桌面还没做实机验证。从旧版升级，先按 <kbd>Ctrl</kbd> + <kbd>Q</kbd> 完全退出，无需清理索引。

首次启动可以直接输入目录。另一块硬盘挂在 `/mnt/data`，就把 `/mnt/data` 单独加进去。扫描主目录时会跳过软链接和子挂载点。

<details>
<summary>目录、快捷键和命令行</summary>

- <kbd>Ctrl</kbd> + <kbd>P</kbd> 打开设置。每个目录都能单独决定是否收录隐藏目录。`~/.cache`、`.git` 等默认排除项可逐项恢复。[查看范围设置](docs/images/1.0-scope.png)
- <kbd>Win</kbd> + <kbd>空格</kbd> 在 X11 下唤起窗口。Wayland 下可把系统快捷键绑定到 `slothfind --show`。
- <kbd>Ctrl</kbd> + <kbd>C</kbd> 复制文件。多按一个 <kbd>Shift</kbd> 就复制路径。
- <kbd>Shift</kbd> + 滚轮横向查看长文件名。表头可以拖动换序。

在完整包的 `SlothFind` 目录中运行下面的命令，会得到[两份同名的报告](docs/images/1.0-example.png)。命令行和窗口共用查询语法，每次运行命令都会读取指定目录。

```sh
slothfind-cli --root ./样本 '季度 报告 !草稿'
```

</details>

[使用指南](docs/QUICKSTART.md) · [构建与开发](docs/DEVELOPMENT.md) · [验证记录](docs/1.0.0.md) · [回退到 Beta 17](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.17) · [反馈问题](https://github.com/skyjt/SlothFind/issues)
