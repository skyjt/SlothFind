# SlothFind · UOS 20 完整 UI 设计稿与 Qt 5.11 工程落地规格（DESIGN.md）

> **设计版本**：Cobalt Compact v2（Stitch 完整多屏版） · 2026-12-11
> **适用基线**：C++17 · Qt 5.11+ Widgets · 统信桌面操作系统 UOS 20 amd64（DDE / X11 & Wayland）
> **云端 Stitch 项目**：[SlothFind · UOS 20 桌面文件搜索完整 UI 设计稿](https://stitch.withgoogle.com/projects/9824320809630111570)（Project ID: `9824320809630111570`）
> **关联 Stitch Design Systems**：
> - 浅色主题：`SlothFind Cobalt Light · Qt5 Compact`（`assets/458916997891475805`）
> - 深色主题：`SlothFind Charcoal Dark · Qt5 Compact`（`assets/2889715223837039664`）

---

## 1.0 Beta 实现补充

原设计的 960 × 485 是初始参考尺寸。小屏下主窗口和选项按桌面可用区域收窄，优先保留结果数、监听状态及保存按钮。结果列使用默认宽度时自适应。窄父目录列保留路径末尾，悬停可读完整路径。选中行只换颜色，文件名和命中词保持原有字重。拖动标题可调整顺序，右键表头可分别恢复默认顺序和列宽。Shift 加滚轮横向查看长名称和路径。长属性和目录覆盖详情可单独滚动。

Beta 17 把常用查询放在等待搜索的区域。空查询时保持列表为空，用户可以选择「今天修改」「PDF 文档」「查看全部」。有搜索条件时收起这组按钮。类型框与搜索框等高，类型图标沿用列表的图形和配色。当前排序列的文字和箭头用强调色，行间画细分隔线。选中行仅以背景和前景色区分。较早设计稿中的字重和选中装饰以此处的实现为准。[界面对照与设计依据](../docs/BETA17.md)

Beta 16 的图标以蓝色文件夹为外轮廓。歪头的树懒从袋口露出，一只爪子搭在前沿，右侧露出一页黄纸。16、20、24 像素使用[小尺寸图稿](../assets/slothfind-small.svg)，加大眼睛和笑弧，省略爪尖和纸页折角。32、48、128 像素使用[标准图稿](../assets/slothfind.svg)。[查看各尺寸和实际窗口](../docs/BETA16.md)

PNG 随 Qt 资源和 hicolor 图标主题安装。运行时无需 SVG 插件。修改图稿后在仓库根目录用 `rsvg-convert` 重新导出。发布构建会对照源码核验安装包里的六张图片。

```sh
for size in 16 20 24 32 48 128; do
    src=assets/slothfind.svg
    out="assets/slothfind-$size.png"
    if [ "$size" -lt 32 ]; then src=assets/slothfind-small.svg; fi
    if [ "$size" = 128 ]; then out=assets/slothfind.png; fi
    rsvg-convert -w "$size" -h "$size" "$src" -o "$out"
done
```

## 01　设计目标与工程边界

本套设计稿在仓库既有「钴蓝 + 灰白/炭灰」视觉语言（[SlothFind-钴蓝版.fig](SlothFind-钴蓝版.fig)、[SlothFind-桌面交互原型.html](SlothFind-桌面交互原型.html)）与 `dev2/dev3` 紧凑化演进的基础上，使用 Google Stitch 补齐**主窗口全状态、首次引导、四页选项窗口、诊断与属性弹窗、托盘与确认套件、深色一致性**共 **12 屏**完整视觉稿，并从设计源头锁定 **Qt 5.11 Widgets 实现可行性与性能红线**：

| 硬性约束 | 设计稿执行口径 | 对应规格 / 测试红线 |
| --- | --- | --- |
| **主窗口顶栏** | 支持 `_NET_WM_MOVERESIZE` 的 X11 桌面将菜单与窗口按钮合为一行，拖动和调整大小交给窗口管理器。其他会话和强制原生模式保留系统标题栏，把菜单放进搜索行。对话框沿用系统外框。 | 规格书 §03 |
| **紧凑高密度列表** | 结果行高 `22–24px`（大字体自动撑高），`960 × 485` 默认窗口完整显示 **15–16 行**结果；`600 × 300` 最小窗口保留四列表头并允许横向滚动。 | `tests/desktop_test.cpp`（`rowHeight <= max(24, font+3)`、`>= 15` 行） |
| **零重渲染特效** | 禁用毛玻璃（backdrop-blur）、多层高斯阴影、大面积渐变与常驻动画定时器，确保低配办公机 Qt 5.11 软件/X11 渲染不掉帧。 | 60Hz 滚动帧间隔 P95 ≤ 20 ms；空闲 CPU ≤ 0.1% |
| **列表纯 `QPainter` 直绘** | 表格内图标、关键词高亮、选区左竖条、悬停底色、对齐与省略全部在 `RowDelegate::paint()` 绘制，**严禁 `setIndexWidget()` 与 `QTableView::item` 复杂 QSS**。 | 百万条首屏 P95 ≤ 50 ms；稳态 PSS ≤ 200 MiB |
| **视觉对比度与控件契约** | 浅/深主题背景锚点保持 `#FFFFFF` / `#222329`，正文与底色亮度差 > 95；保留既有 `objectName`（`searchEdit`、`typeCombo`、`resultView`、`resultCount`、`feedback`、`scopeStatus` 等）。 | `DesktopTest::themeTextContrast` / `workflow` |

---

## 02　完整 12 屏设计稿索引

所有导出高分 PNG 与参考 HTML 均保存在 [`design/stitch/`](stitch/)（清单见 [`design/stitch/manifest.json`](stitch/manifest.json)）：

| 编号 | 设计画面 | 主题 / 尺寸 | 预览图与 HTML | Stitch Screen ID | 规划落地阶段 |
| --- | --- | --- | --- | --- | --- |
| **01** | 主窗口 · 常规搜索结果态 | 浅色 · 960×485 | [PNG](stitch/01-main-light.png) · [HTML](stitch/01-main-light.html) | `6aa277cd6bd34827a9cc386c63526f7d` | dev4（P0） |
| **02** | 主窗口 · 常规搜索结果态 | 深色 · 960×485 | [PNG](stitch/02-main-dark.png) · [HTML](stitch/02-main-dark.html) | `14ef2876be7240ef949b950125e40182` | dev4（P0） |
| **03** | 主窗口 · 多选、右键菜单与反馈条 | 浅色 · 960×485 | [PNG](stitch/03-main-multiselect-menu.png) · [HTML](stitch/03-main-multiselect-menu.html) | `3c9654e7563b4c809ca9d1fe4ababf58` | dev4（P0） |
| **04** | 主窗口 · 异常空态与 600×300 窄窗 | 浅色 · 四态看板 | [PNG](stitch/04-main-states-matrix.png) · [HTML](stitch/04-main-states-matrix.html) | `2a66af518fa443c4a3acbe5f0e00ee18` | dev4 / M2 |
| **05** | 首次使用引导 · 选择查找范围 | 浅色 · 480px 模态 | [PNG](stitch/05-onboarding-first-scope.png) · [HTML](stitch/05-onboarding-first-scope.html) | `d91f31fb3ad44dc2a6859ea402292d74` | M2 / M3 |
| **06** | 选项窗口 · 索引范围页 | 浅色 · 760×485 | [PNG](stitch/06-options-index.png) · [HTML](stitch/06-options-index.html) | `766e2807ef844d57b8054a6b9aba22b8` | M2 / M3 |
| **07** | 选项窗口 · 常规设置页 | 浅色 · 760×485 | [PNG](stitch/07-options-general.png) · [HTML](stitch/07-options-general.html) | `c40d1411d13c480db62f11f52989bbbb` | M3 |
| **08** | 选项窗口 · 搜索设置页 | 浅色 · 760×485 | [PNG](stitch/08-options-search.png) · [HTML](stitch/08-options-search.html) | `ddf439d8f6fe4cb19cf40c62e0e35310` | M3 |
| **09** | 选项窗口 · 快捷键与后台页 | 浅色 · 760×485 | [PNG](stitch/09-options-shortcuts.png) · [HTML](stitch/09-options-shortcuts.html) | `d549dd8624c442e190b906f543e10c90` | M3 |
| **10** | 诊断弹窗 · 目录覆盖详情 & 文件属性 | 浅色 · 460px × 2 | [PNG](stitch/10-dialogs-coverage-properties.png) · [HTML](stitch/10-dialogs-coverage-properties.html) | `c2fa58cd8e174bd49ca9ff5349ca5663` | M2 / M3 |
| **11** | 轻交互套件 · 托盘、语法速查与确认弹窗 | 浅色 · 四件套 | [PNG](stitch/11-tray-syntax-confirm.png) · [HTML](stitch/11-tray-syntax-confirm.html) | `a8eb8efacb7f406db6f7956691661e7a` | M2 / M3 |
| **12** | 深色一致性 · 选项、覆盖详情与错误态 | 深色 · 验证看板 | [PNG](stitch/12-options-dialogs-dark.png) · [HTML](stitch/12-options-dialogs-dark.html) | `1103482dee594057ba50f68929156f54` | M2 / M3 |

---

## 03　Design Tokens（直接映射 Qt `QPalette` 与精简 QSS）

### 3.1 颜色 Token（双主题一一对应）

| 语义角色 | Qt `QPalette` / 归属 | 浅色 Cobalt Light | 深色 Charcoal Dark | 用途说明 |
| --- | --- | --- | --- | --- |
| `surface.canvas` | `QPalette::Base` | `#FFFFFF` | `#222329` | 列表主底色、输入框底色、弹窗正文区（**单测锚点**） |
| `surface.chrome` | `QPalette::Window` / `Button` | `#F6F7F9` | `#292A30` | 菜单栏、搜索条容器、表头、状态栏、弹窗顶/底条 |
| `surface.sub` | `QPalette::AlternateBase` | `#F8F9FB` | `#26272E` | 选项侧栏、指标概览条、快捷键卡片底色 |
| `surface.hover` | `RowDelegate` / QSS `:hover` | `#F4F6FA` | `#2B2D36` | 列表悬停行、菜单项微弱悬浮底 |
| `ink.primary` | `QPalette::Text` / `WindowText` | `#1D2230` | `#F1F2F7` | 文件名、标题、主文案（与底色亮度差 > 180） |
| `ink.secondary` | `QPalette::PlaceholderText` / `RowDelegate` | `#596271` | `#A6AAB9` | 父目录路径、文件大小、修改时间、设置副标题 |
| `ink.muted` | 辅色常量 | `#6B7280` | `#858A9B` | 表头默认字、快捷键提示、禁用态说明 |
| `border.line` | `QPalette::Mid` / QSS border | `#D5D9E1` | `#484A57` | 窗口分区 1px 分隔线、输入框/按钮边框 |
| `border.faint` | `QPalette::Midlight` | `#EAECEF` | `#32343F` | 选项设置项细线、表头中间短竖线 |
| `accent.primary` | `QPalette::Link` | `#3153C9` | `#9CB1FF` | 搜索框 2px 聚焦框、排序列表头高亮、3px 选区左竖条、主按钮、匹配词强调 |
| `accent.on` | 主按钮前景色 | `#FFFFFF` | `#172552` | 实心强调按钮内文字 |
| `selection.fill` | `QPalette::Highlight` | `#EAF0FF` | `#2E3755` | 选中行背景、激活导航项、激活 `Aa`/`/` 胶囊 |
| `selection.ink` | `QPalette::HighlightedText` | `#233E9E` | `#C7D1FF` | 选中行加粗文件名、激活导航文字 |
| `match.tint` | `RowDelegate` 命中词底色 | `#EEF2FF` | `#313B60` | 未选中行内搜索命中片段的微弱衬底（配合加粗 + `accent.primary`） |
| `status.amber.fg / bg` | 警告语义 | `#805515` / `#FAF1DF` | `#ECC275` / `#3B3225` | 部分覆盖、快捷键占用冲突、定位降级提示 |
| `status.danger.fg / bg` | 错误语义 | `#A12C3B` / `#FCECF0` | `#FFA4B0` / `#432C34` | 语法错误红框（`E_QUOTE` 等）、目录不可用、移出确认危险按钮 |

### 3.2 文件类型软色图标徽章（沿用既有 Lucide Sprite 体系）

沿用 [`assets/glyphs-light.png`](../assets/glyphs-light.png) 与 [`assets/glyphs-dark.png`](../assets/glyphs-dark.png)（2x HiDPI 预栅格化条带，零运行时 SVG 渲染成本）：

| 类别 | 浅色 描边 / 底色 | 深色 描边 / 底色 | 列表尺寸 / 弹窗尺寸 |
| --- | --- | --- | --- |
| PDF | `#994737` / `#F9EDE9` | `#EFB1A1` / `#40312E` | 16×16 / 36×36 |
| DOC / TXT / MD | `#365A9A` / `#EDF2FC` | `#ADC8FF` / `#30394C` | 16×16 / 36×36 |
| XLS / CSV | `#85446A` / `#F7EDF4` | `#E2B0D1` / `#41323E` | 16×16 / 36×36 |
| PPT / 图片 / 音频 | `#685195` / `#F1EDF8` | `#CBB6EE` / `#393247` | 16×16 / 36×36 |
| 文件夹 | `#805515` / `#FAF1DF` | `#ECC275` / `#3B3225` | 16×16 / 24×24 |
| 压缩包 / 链接 / 常规 | `#596271` / `#F0F2F5` | `#A6AAB9` / `#2E303A` | 16×16 / 36×36 |

### 3.3 字体、圆角与纵向预算（保证 960×485 ≥ 15 行可见）

| 区域 | 逻辑高度 | 字体与字号 | 圆角 / 边距 |
| --- | ---: | --- | --- |
| 菜单栏（`QMenuBar`） | 合并顶栏约 `35px`，原生模式与搜索框同排 | 系统无衬线（Noto Sans CJK SC）12px；品牌 Bold | 项圆角 4px；品牌与菜单间 1px×14px 竖线 |
| 搜索栏容器（`QHBoxLayout`） | `38–40px` | 输入框 13px Medium；下拉框 12.5px | 输入框高 `28–30px`，圆角 `6px`；边距 `8px 5px` |
| 表头（`ResultHeader`） | `24–26px` | 11.5px Medium；排序列加粗 + `accent.primary` | 12px 居中短竖分隔线，悬停分隔线高亮 |
| 列表行（`QTableView`） | **`22px` 起** | 名称 12.5–13px；父目录 12px；大小/时间 11.5px 等宽 | `qMax(22, fontMetrics().height() + 1)` |
| 状态栏（`QStatusBar`） | `24–26px` | 11.5px；键帽 `<kbd>` 10.5px 等宽 | 键帽圆角 `4px`；语义圆点 `7px` |
| **合计非列表区** | **113–120px** | **剩余视口高度：`365–372px`** | **`365 / 22 = 16.5 行`（安全满足单测 ≥ 15 行）** |

> **关键校验**：485px 窗口高度扣除菜单栏（28）+ 搜索栏（38）+ 表头（25）+ 状态栏（25）= `116px`，剩余 `369px`。按 `22px` 行高计算可见 **16.7 行**，即使在 125%/150% 缩放或较大系统字体撑高到 `24px` 时仍可见 **15.3 行**，稳定通过 `DesktopTest::sortByClickingHeaders` 断言。

---

## 04　逐屏 Qt 5.11 实现方式与源码映射

### 4.1 主窗口（Screen 01 / 02 / 03 / 04）

| UI 区块 | 目标 Qt 5.11 实现方案 | 对应代码位置 |
| --- | --- | --- |
| **顶栏菜单** | `QMenuBar` 保留 `setNativeMenuBar(false)`。合并顶栏中，品牌图标、名称、分隔线、菜单和窗口按钮垂直居中。使用系统标题栏时，菜单与搜索框同行。通过「工具 → 选项…」或 `Ctrl+P` 打开设置。 | [`src/ui/mainwindow.cpp`](../src/ui/mainwindow.cpp) `makeMenus()` |
| **搜索框内联 `Aa` / `/` / `×` 开关** | 在 `QLineEdit#searchEdit` 右侧追加 3 个 `QAction`（`QLineEdit::TrailingPosition`）或在搜索框容器（`QFrame` 内嵌无边框 `QLineEdit` + 2 个 checkable `QToolButton` + 清除 `QToolButton`）。**推荐后者（外框 `QFrame` + 无边框 `QLineEdit`）**：在 Qt 5.11 中 `QAction` 图标无法独立绘制文字胶囊背景，`QFrame` 容器方案通过 `focusInEvent`/`focusOutEvent` 切 `focused=true`、`invalid=true` 动态属性，可 100% 精准还原 2px 钴蓝/红色聚焦框与 `Aa`/`/` 胶囊高亮，同时保持 `searchEdit` 的 `objectName` 和全部键盘/IME 事件不变！ | `src/ui/mainwindow.cpp` 构造函数 & `setAppearance()` |
| **类型下拉框 `QComboBox#typeCombo`** | 补齐 QSS `QComboBox::drop-down { border:0; width:24px; background:transparent; }` 与 `QComboBox::down-arrow { image: url(:/chevron-light.png); width:12px; height:12px; }`（深浅两态随 `setAppearance()` 切换），彻底消除 Fusion 凸起方框。 | `src/ui/mainwindow.cpp` `setAppearance()` |
| **表头 [`ResultHeader`](../src/ui/resultheader.cpp)** | **删除 QSS 中写死 `QHeaderView::section { color:%5; }`**，重写 `ResultHeader::paintSection()`：1) 按 `ResultModel::headerData()` 的 `Qt::ForegroundRole` 渲染排序列钴蓝/浅蓝高亮；2) 第 2 列（大小）使用 `Qt::AlignRight \| Qt::AlignVCenter` 与下方数据对齐；3) 用 `QPainter` 在每列右边缘绘制高 12px 的居中淡竖线（悬停分隔线 ±3px 时高亮为 `accent.primary`）；4) 右键菜单提供「重置默认列宽」信号，清除 `preferred_` 和配置键 `resultColumnWidths`。*注：保留 `headerData(2)` 返回 `"大小 ↓"` 以保持与 `desktop_test.cpp` 第 173 行兼容。* | `src/ui/resultheader.h/.cpp`、`src/ui/resultmodel.cpp` |
| **结果表 `QTableView#resultView` + `RowDelegate`** | 1) 轻量子类 `ResultView : public QTableView`，开启 `viewport()->setMouseTracking(true)`，仅在 `mouseMoveEvent` / `leaveEvent` 记录 `hoveredRow_`，行变更时仅对 `oldRow` 和 `newRow` 两行调用 `viewport()->update(visualRect)`；2) 在 `RowDelegate::paint()` 内完成四件事：绘制 hover 底色、选中底色 + 3px 左钴蓝条、按列设前景色（第 0 列 `ink.primary`，第 1/2/3 列 `ink.secondary`）、对第 0 列可见行用 `QTextLayout` 分段绘制命中词高亮（加粗 + 强调色 + 淡底）；3) 第 2/3 列使用等宽数字字体（`QFontDatabase::systemFont(QFontDatabase::FixedFont)` 或 `StyleHint::Monospace`），大小统一格式化为 `B / KiB / MiB / GiB`，目录显示 `—`。 | `src/ui/mainwindow.cpp` `RowDelegate`、`src/ui/resultmodel.cpp` |
| **表内空状态与底部进度条** | 在 `table_->viewport()` 上按需显示一个轻量子控件 `EmptyStateWidget`（仅 `model_->rowCount() == 0` 且有对应状态时 `show()`，有结果立即 `hide()`，不阻塞键盘聚焦），支持等待搜索、未选目录、语法错误、部分覆盖无匹配、常规无匹配、读取中等状态。在底部状态栏的快捷键区域显示 6px 高的进度条和步骤说明。扫描时显示已读取数和子目录，逐项匹配时显示已检查数、总数和百分比。窄窗口优先保留数字。 | `src/ui/emptystate.h/.cpp`、`src/ui/mainwindow.cpp` |
| **非打断式内联反馈条（Toast Banner）** | 在 `table_` 与 `statusBar()` 之间放置一个默认 `hide()` 的单行 `QFrame`（高 32px，左侧 3px 钴蓝/琥珀/红色条，1 个文案 `QLabel` + 1 个可选动作 `QPushButton` + 关闭 `QToolButton`），用单次 `QTimer`（5 秒，隐藏窗口即停）自动收起，用于复制成功、文件已变化失效提示、定位降级「手动打开父目录」等，**永远不抢搜索框或列表焦点**。 | `src/ui/mainwindow.cpp` |
| **状态栏 `QStatusBar`** | 1) 保留 `count_`（`resultCount`）、`message_`（`feedback`，用于错误与短提示兼容 `desktop_test`）、`coverage_`（`scopeStatus`）、`shortcutNotice_`；2) 快捷键提示改用带边框背景的富文本/小型 `QLabel` 键帽组，按窗口宽度渐进隐藏（< 860px 隐藏「复制」，< 720px 全部隐藏）；3) `coverage_` 和 `shortcutNotice_` 通过自定义轻量绘制或 `QIcon` 绘 7px 实心语义圆点（蓝 / 琥珀 / 红）。 | `src/ui/mainwindow.cpp` `status()` |
| **扁平滚动条（深浅自适应）** | 在 `setAppearance()` 中为 `QScrollBar:vertical / horizontal` 添加精简 QSS（宽/高 8px、隐藏上下/左右箭头按钮 `sub-line`/`add-line { width:0; height:0; }`、滑块圆角 4px、浅/深色自动匹配）。 | `src/ui/mainwindow.cpp` `setAppearance()` |

### 4.2 首次引导、四页选项窗口与诊断弹窗（Screen 05 – 12）

| 子界面 | Qt 5.11 控件结构 | 关键设计要点与实现细节 |
| --- | --- | --- |
| **首次引导弹窗（Screen 05）** | `QDialog`（固定宽 480px，`setModal(true)`）+ `QVBoxLayout` + 自定义勾选卡片行（`QFrame` + `QCheckBox` + 2 行 `QLabel` + 卷类型徽标）+ `QFileDialog::getExistingDirectory` 按钮 + 隐私说明 `QFrame` + 底部 `QDialogButtonBox`。 | 替换当前 [`MainWindow::chooseRoot()`](../src/ui/mainwindow.cpp#L331-L362)；若主目录位于网络盘，自动高亮提示选择本地根（规格书 §02）。 |
| **统一「选项」窗口（Screen 06 / 07 / 08 / 09 / 12）** | 单一 `OptionsDialog : public QDialog`（初始 `760 × 485`），主内容为 `QHBoxLayout`：左侧固定 164px `QListWidget`（4 项：`常规 / 索引 / 搜索 / 快捷键与后台`，自定义轻量委托绘制 3px 左侧钴蓝选中条），右侧 `QStackedWidget`（4 个独立 `QWidget` 子页），底部统一状态提示条 + `完成` 按钮。 | 1) **延迟创建、关闭即销毁（`WA_DeleteOnClose`）**，常驻内存占用为 **0**；2) 快捷键页复用现有 `GlobalShortcut` 校验逻辑并保留 `globalShortcutEdit` / `loginStartup` / `shortcutFeedback` 对象名以兼容 `DesktopTest::residentSettingsAndClose`；3) 开关控件可用纯 `QCheckBox` 自定义 QSS 胶囊样式（零动画帧开销）或轻量 `QPainter` 静态开关。 |
| **目录覆盖详情 & 文件属性（Screen 10 / 12）** | 独立 `QDialog`（宽 460px）+ 顶部状态/文件头（36px 图标徽标 + 标题/副标题）+ `QFormLayout` 键值对（标签右/左固定 96px，值支持 `Qt::TextSelectableByMouse` 与自动折行）+ 底部动作按钮（覆盖详情：`索引范围 / 重新校验 / 完成`；属性：`复制绝对路径 / 在父目录中定位 / 完成`）。 | 替换纯文本 `QMessageBox::information`（`showCoverage()` 与 `Action::Properties`）；目录大小不递归统计，直接显示 `—`（规格书 §07）。 |
| **托盘菜单、语法速查与确认弹窗（Screen 11）** | 托盘沿用 `QSystemTrayIcon` + `QMenu`（通过首行 disabled/widget header 或菜单文本展示当前状态，补充快捷键提示文本）；语法速查与确认框采用简洁 `QDialog`（移出目录弹窗明确标红危险按钮样式并强调「仅移出索引，保留磁盘文件」）。 | 所有弹窗继承应用 `QPalette` 与 `MainWindow` 外观模式，深色模式下自动切换 Charcoal Dark 配色（见 Screen 12）。 |

---

## 05　性能、内存与资源影响评估（针对百万条目录项与 UOS 20）

每一项新增的 UI 视觉优化都必须在百万条规模下**可计量、零回归**：

| 优化项 | 潜在性能风险 | 规避方案与实测/预算影响 |
| --- | --- | --- |
| **1. 搜索关键词高亮** | 若在后台查询阶段为百万条结果全量保存高亮偏移区间，将暴增内存与查询耗时；若在 `paint()` 里用 `QTextDocument` 富文本渲染，每帧创建销毁会导致滚动掉帧。 | **仅对当前视口可见的 ~16–30 行按需计算匹配区间**（从 `Search` 提取去重后的字面词列表，只对当前绘制行的 `e.name` 执行轻量折叠匹配），并用栈上 `QTextLayout` / 分段 `QPainter::drawText` 绘制。单帧 16 行额外耗时 **< 0.3 ms**，全量内存增量 **0 B**。 |
| **2. 悬停行高亮（Hover）** | 若鼠标移动时触发整个 `QTableView` 重绘，快速划过会导致多余 CPU 占用。 | 在 `ResultView::mouseMoveEvent()` 中比较 `row == hoveredRow_`；仅当行号变化时，只对 `oldRow` 与 `newRow` 两行的矩形区域调用 `viewport()->update()`。单次重绘面积仅 2 行（~44px 高），CPU 增量可忽略；离开表格立即清 `-1`。 |
| **3. 精简 QSS vs `QTableView` 滚动** | Qt 5 中给 `QTableView::item`、`QTableView::item:hover`、`QTableView::item:selected` 写 QSS 规则会触发每单元格样式表解析，在百万行快速滚动时容易使帧间隔突破 20 ms。 | **严格禁止对 `QTableView::item` 使用任何 QSS**。整张表只留 `QTableView { border:0; }`，行背景、悬停态、选中态、文字色、左侧 3px 竖条、关键词高亮**全部在 `RowDelegate::paint()` 用 `QPainter` 直绘**。预计 60Hz 滚动帧间隔维持 < 4–8 ms（远低于 20 ms 门槛）。 |
| **4. 图标与资源内存** | 若按每个文件动态调用 `QFileIconProvider` 查询系统 MIME 图标，I/O 阻塞主线程且缓存难控。 | 继续复用预打包的 2x PNG 条带 [`assets/glyphs-light.png`](../assets/glyphs-light.png) / [`assets/glyphs-dark.png`](../assets/glyphs-dark.png)（仅增加 2 个 12px chevron 箭头小图），进程常驻图标内存 **< 200 KiB**（远低于 8 MiB 上限），零磁盘 I/O。 |
| **5. 进度条与反馈条定时器** | 隐藏到托盘后持续播放动画或轮询进度会增加空闲 CPU 开销。 | 仅在窗口可见且有扫描或查询任务时每 200 毫秒读取一次进度。短查询不显示进度条。暂停、隐藏和完成时停止进度更新。操作反馈使用单次定时器，隐藏时停止。 |
| **6. 选项窗口与二级弹窗内存** | 若随 `MainWindow` 启动常驻实例化 4 页选项与多个弹窗，会抬高基线 PSS。 | 全部二级窗口（`OptionsDialog`、覆盖详情、属性、语法速查、首次引导）均**按需构造、关闭即销毁（`WA_DeleteOnClose` 或栈对象 `exec()`）**，常态 PSS 增量 **0 MiB**。 |
| **7. Qt 5.11.3 老版本兼容性** | Qt 5.11 缺少 Qt 5.15+ 的部分新 API（如 `QFontMetrics::horizontalAdvance` 已注意兼容，部分 QSS 伪状态或 `QLineEdit` 行为与新版有差异）。 | 1) 不使用 `QGraphicsDropShadowEffect`（X11 下高分屏易花屏且耗 CPU）；2) 全部弹窗与菜单阴影交给 UOS DDE 窗口管理器处理；3) 切换外观时沿用 [`setAppearance()`](../src/ui/mainwindow.cpp#L719-L722) 先清空旧 `styleSheet` 再装新 `QPalette` 的顺序，兼容 Qt 5.11 unpolish 行为；4) 所有改动均须在 Debian 10（GCC 8.3 / Qt 5.11.3 / glibc 2.28）复跑 `ctest` 与 `resident_x11.py`。 |

---

## 06　建议开发落地顺序

为确保每次提交都小步可构建、可测试、可实机验证，建议分三阶段按设计稿推进：

1. **阶段 A（dev4 · 主窗口视觉与可扫视性升级，对应 Screen 01–04）**
   - 改造 `searchEdit` 容器，落地内联 `Aa` / `/` 模式开关 + 错误 2px 红框；
   - 精修 `QComboBox` 下拉箭头与深浅色扁平 `QScrollBar`；
   - 重写 `ResultHeader::paintSection()` 修复排序列钴蓝高亮、右对齐「大小」表头、12px 短分隔线与右键「重置默认列宽」；
   - 升级 `RowDelegate::paint()` 与 `ResultModel`：主次文字色分级、可见行关键词高亮、Hover 局部脏绘、等宽数字与统一字节单位；
   - 落地表内 `EmptyStateWidget`（空态/错误/部分覆盖/未选范围）、非打断式内联反馈条、状态栏键帽与语义圆点，清理 `eventFilter` 中 `Esc` 死代码；
   - 更新并跑通 `tests/desktop_test.cpp` 与 `tests/resident_x11.py`，按规格书 §15 复测 15k/百万条查询与滚动帧间隔。
2. **阶段 B（M2 配合 · 首次引导、覆盖详情与扫描反馈，对应 Screen 04C / 05 / 06 / 10 左 / 12）**
   - 落地新版「首次选择查找范围」弹窗、「目录覆盖详情」结构化弹窗、底部进度条与索引状态徽标。
3. **阶段 C（M3 完整桌面体验 · 四页选项窗口与全套轻交互，对应 Screen 06–12）**
   - 整合统一的 4 页 `OptionsDialog`（常规 / 索引 / 搜索 / 快捷键与后台，吸收现有 `Resident::settingsDialog`）；
   - 升级「文件属性」「查询语法速查」「移出目录确认」「批量打开确认」弹窗与托盘状态菜单；
   - 补齐窗口尺寸位置持久化（含屏幕校准）与向外拖放，在目标 UOS 20 amd64 DDE 实机完成 D01–D08 验收。
