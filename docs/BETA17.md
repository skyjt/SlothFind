# 树懒查找 1.0 Beta 17 · 更好辨认的搜索和筛选

**可以直接打字，也可以先点一个常用查询。** 选择「全部类型」并清空搜索框时，中央只显示树懒、提示和三个入口。后台继续监听文件变化。

![等待搜索时的窗口](images/beta17-idle.png)

| 入口 | 搜索框里会出现 | 适合用来找 |
| --- | --- | --- |
| 今天修改 | `dm:today` | 当天改过的文件或目录 |
| PDF 文档 | `ext:pdf` | PDF 文件。还可以改成 `ext:pdf 报告` 继续筛选 |
| 查看全部 | `*` 或 `wfn:*` | 已收录的所有项目。开启完整路径匹配时自动用后者 |

## 从同名文件里选对一份

在这组样本里，研发部和财务部各有一份「季度报告.txt」。顺着淡分隔线往右看，就能分清两份文件的修改时间和父目录。蓝色表头指示当前排序列。选中行仅换颜色，文件名保持原有宽度。

![浅色窗口，已按名称排序并选中一份长文件名的报告](images/beta17-main.png)

![深色窗口中的相同查询](images/beta17-dark.png)

[对照 Beta 16 的结果窗口](images/beta16-main.png) · [查看 200% 缩放下的菜单、搜索栏和表头](images/beta17-retina.png)

## 看清哪些条件正在生效

下图中，**Aa**、文件夹和「文档」都有底色，表示同时开启了区分大小写、完整路径匹配和文档筛选。清空关键词后，类型筛选依然有效。切回「全部类型」即可回到等待搜索的界面。

![开启三个筛选条件后的结果](images/beta17-filter.png)

[八种类型选项](images/beta17-types.png) · [无匹配时清除筛选](images/beta17-empty.png) · [引号未闭合时返回搜索框](images/beta17-invalid.png)

窄窗口优先保留文件扩展名和父目录末尾。悬停可看完整路径。拖动表头右边界可以拓宽列，按住 **Shift** 滚动滚轮可以横向查看。

![488 × 328 的深色窗口，缩放 125%](images/beta17-small.png)

## 设置与索引范围

设置页用留白和细线区分匹配方式、历史记录、排序和延时。首次使用时可以直接输入目录。另一块磁盘通过软链接或子挂载点出现在主目录时，需添加它的实际路径。

[首次选择范围](images/beta17-scope.png) · [索引范围与隐藏目录](images/beta17-index.png) · [搜索设置](images/beta17-options.png)

## 设计参考与取舍

逐项查看了[原帖](https://x.com/edosan_ai/status/2137156585520779473)中的 11 个入口。评估时重点看能否直接搜索、能否一眼辨认生效的条件，以及每屏能显示多少文件。

| 参考页面 | 采用与取舍 |
| --- | --- |
| [The Internet Designs](https://theinternetdesigns.com) 的 Ctrl+K 搜索和[应用案例](https://theinternetdesigns.com/apps) | 输入、分类和键盘操作各有位置。主窗口保留单行搜索，快捷键提示留在底部。 |
| [Modulify](https://modulify.ai) 和[模板分类](https://modulify.ai/templates) | 借鉴输入旁的常用示例、选中分类的底色。三个入口只在等待输入时出现，给搜索结果留足空间。 |
| [Neat Icons 文件分类](https://neaticons.com/icons/category/files) 与 [CTA Gallery 导航](https://www.cta.gallery/categories/navigation) | 小图标配短文字，按钮直接说明会找到什么。复用应用内文件图标，用 Qt 绘制时钟和方格。 |
| [Godly](https://godly.website) / [Recent](https://recent.design/app-store-screenshots)、[Shotreel](https://shotreel.app) | 参考截图的展示方式。发布页直接给出可比较的窗口原图，保留真实字号和行距。 |
| [Motion](https://motionin.design)、[WedoFlow](https://wedoflow.com)、[Landdding](https://landdding.com)、[Wonderlist](https://wonderlist.design) | 动效、大片留白和多栏卡片会分散阅读长列表时的注意力，或减少一屏可见的行数。本版沿用静态反馈和紧凑表格。 |

以上站点只用于设计参考。应用无需联网，不加载外部字体或图标。

## 验证范围

[窗口截图和回归测试](https://github.com/skyjt/SlothFind/actions/runs/52331096397)使用 Debian 10 amd64、Qt 5.11、Xvfb 和 Openbox。截图来自 Qt 窗口和本地样本，测试覆盖快捷查询、清空、类型筛选、路径开关、列表选择、排序和跨进程拖动。960 × 485 窗口可完整显示至少 15 行，截图中的样本共命中 14 项。

### 空闲重绘与列表绘制

[同机对照](https://github.com/skyjt/SlothFind/actions/runs/52331224477)在同一个 X11 测试环境先后运行两个版本，使用相同的 14 个文件。关闭输入光标闪烁，在等待输入和选中第 6 行时分别静置约 12 秒，记录结果列表视口收到的绘制事件。随后预热 30 次，再将整个视口绘制到内存图像 300 次。

| 版本 | 空查询重绘 | 有结果时重绘 | 整屏绘制中位数 | 整屏绘制 P95 | 进程峰值内存 |
| --- | --- | --- | --- | --- | --- |
| Beta 16 | 0 次 | 0 次 | 2.473 ms | 2.549 ms | 50.8 MiB |
| Beta 17 | 0 次 | 0 次 | 2.524 ms | 2.618 ms | 49.9 MiB |

两版都保留了原选择，两段静置期各自累计的进程 CPU 时间均小于 0.2 ms。这个样本里新版本的整屏绘制 P95 多了约 0.07 ms。测量仅覆盖列表绘制，不能据此推断搜索延迟或机械硬盘建库速度。未模拟 DDE 合成器和外部文件持续变化。

## 发布包复核

[正式构建](https://github.com/skyjt/SlothFind/actions/runs/52331912759)完成后，重新下载了 [Beta 17](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.17) 的六个附件。三组 SHA-256 均通过，完整试用包中的 DEB 与单独下载的安装包一致。

[下载复测](https://github.com/skyjt/SlothFind/actions/runs/52332007137)在断网的 Debian 10 容器内从 Beta 16 升级到 Beta 17，核对权限恢复和查询结果后回退到 Beta 16。另用发布包向本地 Chrome 页面拖动文件。普通拖动收到 1 个，按住 Ctrl 拖动收到选中的 3 个，回到普通拖动后仍为 1 个。

UOS 20 实机、目标 DDE 会话和机械硬盘上的实际表现仍待验证。可按[实机测试](BETA-TESTS.md)记录系统构建号、缩放比例和复现步骤。
