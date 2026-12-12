# SlothFind（树懒查找）

SlothFind 是面向统信桌面操作系统 V20 的本地文件名搜索工具。名字取自《疯狂动物城》里树懒 Flash 开快车的反差。用户输入“报告”就能看到文件和所在目录，按 Enter 打开、Ctrl+Enter 定位，或 Ctrl+C 后到文件管理器粘贴。

## 项目准则（置顶）

1. **结果和操作都要正确。** 验收同时核对完整命中集合、排序和用户实际操作的文件。同名替换后，旧选择立即失效。覆盖不全时，零结果显示“已收录范围内无匹配”。
2. **优先复用已有索引。** 先测办公镜像已有的索引和成熟成品。能满足要求的层直接复用，记录可以省掉的模块及仍需在本项目验收的行为。每个受支持组合只维护一种主索引来源。
3. **普通用户、本地、离线。** 默认只索引本地主目录的名称和必要属性。搜索词与完整路径留在本机，诊断用合成样本。安装沿用单位现有签名策略，运行沿用当前用户权限和监听配额。
4. **分别计量查询和后台开销。** GUI 线程处理输入与绘制，索引由事件驱动。百万条上的引擎、正确首屏、增量延迟、内存和空闲 CPU 分项计量，任何一项都能单独暴露回归。
5. **桌面操作以用户看到的结果验收。** 定位要在正确父目录选中目标，复制要在 DDE 实际粘贴出正确文件。覆盖范围、操作降级和失败原因在界面可见。
6. **UOS 20 amd64 是首批发布的硬性门槛。** 按实际办公镜像构建号和桌面会话声明支持，保留同机样本与原始结果。新增依赖记录具体版本、许可、离线来源和退出办法。通过、失败、降级、未测分别如实填写。

## 开发试用版

**0.1.0~dev11** 修复了一个无权限目录拖累整个索引的问题。比如共享目录临时失去读取权限，其他目录仍会实时更新，选中的文件也会保留。程序只重试出错的位置，间隔从 15 秒逐步延长到 5 分钟。收到权限恢复通知会立即复核。按 Ctrl+P 打开「索引范围」，可以查看各目录的状态、监听数、校验时间和失败原因。增减目录或修改排除项时，稳定监听中的其他目录无需重新遍历。

首次建库时就能搜索，已经核验的首批结果会先显示，完整校验结束后给出全部命中。再次启动时也会复核退出期间的新建、改名和删除。用 `dm:today` 查今天修改的文件，窗口可见时会在本地跨日后更新。

文件或父目录在同一查找根内改名或移动，只要能确认还是原对象且仍匹配查询，选区就会跟到新路径。同名替换、跨根或无法确认身份时取消旧选择。复制超过 1 万项或编码后超过 8 MiB 时会先询问。部分项目无法复制时，可以只复制有效项，也可以取消并保留原剪贴板。

保持搜索框中的文字不变，在所选目录新建文件，匹配项会自动出现。改名或删除后，列表也会自动更新。在启动器打开「SlothFind 树懒查找」，勾选要查的本地目录，输入 `报告 ext:pdf`。命中的“报告”会高亮。搜索框右侧的 `Aa` 切换大小写，`/` 切换完整路径匹配。按 ↓ 进入结果，Enter 打开，Ctrl+Enter 在父目录中定位。

结果列表采用紧凑行距。点击名称、父目录、大小或修改时间表头即可排序，再点同列反转。大小首次从大到小，修改时间首次从新到旧。拖动任一表头右边界，松手即保存四列宽度。搜索、排序、缩放窗口、后台唤起和重启都保留手调值。窄窗口可横向滚动，右键表头可恢复默认列宽。

X11 会话中默认按 **Win+空格** 唤起窗口并选中搜索文本。关闭窗口默认在后台常驻，Ctrl+Q 完全退出。按 Ctrl+P 打开选项，在「常规」可开启登录时后台启动，在「快捷键与后台」可改键。桌面已占用此组合或使用 Wayland 时，可在系统自定义快捷键中绑定 `slothfind --show`。

在「索引范围」可增减包含目录、添加排除目录或暂停本次扫描。在「搜索」可设置默认排序和匹配方式，查询历史默认关闭。窗口隐藏时继续监听，重新唤起会显示最新结果。右下角的「实时监听」可查看覆盖情况和监听数量。dev11 安装包在监听配额不足时每 15 秒重新校验。

**main 的后续修订**　配额不足时显示「监听受限」。程序间隔 15 秒至 5 分钟探测可用性，配额继续耗尽时保留现有结果，恢复后校验缺少监听的范围。期间未监听目录的结果可能过期，按 F5 可主动校验。图形界面和 `slothfind-cli` 指定 `--root` 时也会沿用已保存的排除项，`--exclude` 可追加排除项。

[下载 dev11 amd64 开发包](dist/slothfind_0.1.0~dev11_amd64.deb) · [SHA-256](dist/slothfind_0.1.0~dev11_amd64.deb.sha256) · [dev11 测试报告](docs/UOS20-amd64-dev11-验证.md) · [原始测试记录](dist/slothfind-dev11-benchmark.tar.gz)

这是 Debian 10 amd64、Qt 5.11.3 参考环境验证过的开发包。目标 UOS 20 办公镜像和 DDE 实机仍待验收。[dev10 版本记录](docs/UOS20-amd64-dev10-验证.md) · [dev10 桌面实测](docs/dev10-桌面逐项验收.md)

## 桌面 UI 设计

当前设计采用灰白和炭灰两套底色。钴蓝标出键盘焦点、选中行和主操作，名称与父目录并排，便于辨认同名文件。最新的 Google Stitch 设计含 12 屏，覆盖紧凑列表、首次选择目录、四页选项及桌面弹窗。下面两张是 dev10 在云端 X11 桌面上的实际窗口。[主窗口实测](dist/SlothFind-dev10-实测主窗口.png) · [索引设置实测](dist/SlothFind-dev10-实测索引设置.png)

[完整 UI 设计与 Qt 5.11 落地规格（DESIGN.md）](design/DESIGN.md) · [Stitch 12 屏导出清单](design/stitch/manifest.json) · [分层设计稿（.fig）](design/SlothFind-钴蓝版.fig) · [离线交互原型](design/SlothFind-桌面交互原型.html) · [浅色主窗口](design/SlothFind-主窗口.png) · [深色主窗口](design/SlothFind-深色主窗口.png)

## 架构结论

**建议保留 Qt 5 原生前端，优先复用办公机已有的文件名索引。现有索引达不到首版要求时，再自建用户索引。** 项目自己的价值在中文查询的确定含义、结果可信度和与 UOS 桌面环境（DDE）文件管理器的配合。查找过程中遇到的事务恢复、字符折叠、拖放和文件传输，都有成熟实现可以承担。

| 路线 | 可以省下什么 | 何时采用 |
| --- | --- | --- |
| Qt 5 前端接目标机已有索引 | 省下遍历、挂监听、写缓存及退出后追赶的整套实现 | M0 优先验证系统候选。普通用户能取得完整候选、可靠识别覆盖状态，在指定目录、权限、中文与时延测试均通过时采用。同一组合只接入通过的一种。 |
| Qt 5 前端接 SlothFind 用户索引 | 复用系统库和桌面协议，自己负责目录项身份、事件对账及查询语义 | 系统接口缺失、读不到完整候选、无法识别覆盖缺口或实测超预算时采用。基线为 Linux inotify、单写者、紧凑只读内存视图、SQLite 事务缓存。 |
| 以 FSearch 成品为基础适配 | 若成品已满足需求，可一并复用查询器、窗口、列表和索引 | 若项目愿意采用 GTK 3 及相应 GPL 分发方式，可凭实机对照和需要长期维护的补丁清单另作产品决定。现阶段沿用原规格的 Qt 5 路线。 |

当前开发版使用普通用户级 Linux inotify 和系统 SQLite 3。首次启动从所选目录建立索引。下次启动利用缓存定位候选项，按当前文件系统的身份与权限恢复结果。磁盘空间不足时显示“仅内存运行”，搜索和实时更新继续可用。UOS 办公镜像的系统索引复用评估和 DDE 验收留到功能完善后进行。

首个发行批次优先选出能覆盖指定办公组合的一种主后端。只有实测表明不同镜像需要不同做法，才评估新增适配器的长期成本。

## 开源调研与取舍

调研核对日期为 2026-12-10。表中版本是本次比对的上游版本，办公镜像里的包版本和策略由 M0 记录。

| 对象 | 核实了什么 | 对 SlothFind 的决定与依据 |
| --- | --- | --- |
| FSearch 0.3.2 | 从 0.3 起可按根监听，0.3.2 改进增量排序和更新。0.3.2 的构建要求 GTK ≥ 3.22、GIO Unix ≥ 2.62。内部静态库同时编入查询、窗口、剪贴板和资源，安装目标是应用。包声明 GPL-2.0-or-later。 | 作为**成品复用候选和真实文件树基准**，不预设有可链接的独立 Qt 引擎。按根开启监听，记录实际使用的 fanotify 或 inotify、启动重扫、配额不足表现，与本机旧包分列。[版本公告](https://github.com/cboxdoerfer/fsearch/releases/tag/0.3) · [0.3.2 更新](https://github.com/cboxdoerfer/fsearch/releases/tag/0.3.2) · [构建目标](https://github.com/cboxdoerfer/fsearch/blob/0.3.2/src/meson.build) · [监听边界](https://github.com/cboxdoerfer/fsearch/wiki/Database-update#fs-monitoring) · [分发许可](https://github.com/cboxdoerfer/fsearch/blob/0.3.2/debian/copyright) |
| deepin 的文件名搜索库 `libdfm-search`（util-dfm） | 上游打包规则区分 V20 对应的 Qt 5 包名与较新环境的 Qt 6 包名。文件名接口提供筛选，`Indexed` 查询已有索引，`Realtime` 的上游含义是按查询遍历。所查文件标注 GPL-3.0-or-later。 | 与 Qt 方案最接近，**优先探测已有的 Qt 5 文件名接口**。只启用文件名模式，验证根覆盖、短中文词、全量结果、取消、原始路径及许可。发现回落到逐次扫盘要单独记录。具体包及索引服务的可用性以单位镜像为准。[打包规则](https://github.com/linuxdeepin/util-dfm/blob/6006907f2683cc9f32a7a5ddc90e101c373b0cff/debian/control) · [模式说明](https://github.com/linuxdeepin/util-dfm/blob/6006907f2683cc9f32a7a5ddc90e101c373b0cff/src/dfm-search/dfm-search-client/README.md) · [接口及许可](https://github.com/linuxdeepin/util-dfm/blob/6006907f2683cc9f32a7a5ddc90e101c373b0cff/include/dfm-search/dfm-search/filenamesearchapi.h) |
| deepin-anything / DDE 全局搜索 | deepin-anything 的一版 D-Bus XML 提供 `hasLFT`、`search` 和带偏移的查询，字符串结果的原始字节往返需要验证。7.1.3 的打包清单已有 Qt 6、独立服务及 DKMS 包。DDE 全局搜索还聚合应用和文档。 | 优先读取**镜像已有**的可用服务。核验调用方权限、结果分页、离线变化及原始路径。不以新增内核模块、全盘建库或修改共享服务全局配置为安装条件。全局搜索作桌面体验对照。[旧接口快照](https://github.com/linuxdeepin/deepin-anything/blob/727d59f487f7cb8697e1815cd52a2d3c5f3179d9/src/server/backend/dbusservice/com.deepin.anything.xml) · [7.1.3 打包](https://github.com/linuxdeepin/deepin-anything/blob/7.1.3/debian/control) · [分版本许可](https://github.com/linuxdeepin/deepin-anything/blob/7.1.3/README.md) · [DDE 全局搜索](https://github.com/linuxdeepin/dde-grand-search/blob/f942a6a3fa192633cab775e6ab764416236163fa/README.md) |
| plocate / updatedb、GNU find | plocate 的三字节倒排能加快已有路径库的查询，更新由 updatedb 完成。上游还说明 `-i` 的折叠范围有限。GNU find 可以直接枚举磁盘。 | plocate 用于静态路径查询对照。GNU find 在独立合成目录中提供原始路径集对账，使用 NUL 分隔。开发侧可以复用这两个工具，产品无需为此增加运行依赖。[plocate 原理](https://plocate.sesse.net/) · [查询语义](https://plocate.sesse.net/plocate.1.html) · [更新行为](https://plocate.sesse.net/updatedb.8.html) · [GNU findutils](https://www.gnu.org/software/findutils/) |
| SQLite 3 / FTS5 | SQLite 提供事务、回滚日志和崩溃恢复。FTS5 的 trigram 按 Unicode 字符切分，`MATCH` 对少于三字符的子串无命中，`LIKE` 模式缺少可提取的三字符片段时会扫描。 | **用户索引路线直接用系统 SQLite 作可重建缓存**，文件名用 BLOB，常规查询走内存。中文“报”“报告”都是正常输入，只有在同机测试证明有收益时，才用三元索引筛选候选项。SQLite 为公有领域，按系统发行包登记。[事务](https://www.sqlite.org/transactional.html) · [回滚日志](https://www.sqlite.org/lockingv3.html) · [短词限制](https://www.sqlite.org/fts5.html#the_trigram_tokenizer) · [许可](https://www.sqlite.org/copyright.html) |
| Qt 5、GLib、freedesktop.org、Linux | Qt 提供按需取数的列表模型、文件 URI、剪贴板和拖放。FileManager1 定义定位与属性接口，GLib 提供 NFC 和完整大小写折叠。Qt 的 QFileSystemWatcher 公开文件或目录变化信号，Linux inotify 另外给出移动 cookie 与队列溢出。 | 直接复用前述桌面与 Unicode 能力。自建索引时直接接收 inotify 事件，补上逐目录监听及失步对账。粘贴时由 DDE 传输文件。Qt 模块、GLib 与发行包分别登记许可。[Qt 剪贴板](https://doc.qt.io/archives/qt-5.15/qclipboard.html) · [FileManager1](https://wiki.freedesktop.org/Specifications/file-manager-interface/) · [NFC](https://docs.gtk.org/glib/func.utf8_normalize.html) · [大小写折叠](https://docs.gtk.org/glib/func.utf8_casefold.html) · [Qt 监听接口](https://doc.qt.io/archives/qt-5.15/qfilesystemwatcher.html) · [inotify](https://man7.org/linux/man-pages/man7/inotify.7.html) |

所查 util-dfm 的索引策略在不限数量时以索引文档数作为上限，并逐条构造结果路径。百万条空查询应实测从库返回到 Qt 列表可用的时间和峰值内存。所查 deepin-anything 旧接口的 XML 只声明了添加路径完成的 addPathFinished 信号，需要在实机寻找可用的逐项变化或失步通知。只有查询接口时，仍缺少承接实时索引的证据。[util-dfm 索引策略](https://github.com/linuxdeepin/util-dfm/blob/6006907f2683cc9f32a7a5ddc90e101c373b0cff/src/dfm-search/dfm-search-lib/filenamesearch/filenamestrategies/indexedstrategy.cpp) · [deepin-anything 接口](https://github.com/linuxdeepin/deepin-anything/blob/727d59f487f7cb8697e1815cd52a2d3c5f3179d9/src/server/backend/dbusservice/com.deepin.anything.xml)

链接 GPL 组件、修改成品再分发、只在测试机做行为对照，是三种不同的使用方式。选型记录要写清实际采用的方式、对应包的许可证和随包义务。SlothFind 自身的分发许可证待项目方确定。[Qt 5 模块许可](https://doc.qt.io/archives/qt-5.15/licensing.html)

## 对原设计的主要修订

| 原规格位置 | 影响开发的判断 | 修订 |
| --- | --- | --- |
| §8–12、§19 从自建内核起步 | 最贵的代码可能正是桌面已经维护的索引。 | 在 M0 加一项可结束自建工作的选型验证。系统路线通过后，取消本项目的扫描器、事件队列和缓存写入任务。 |
| §12 的快照、增量日志、校验码、裁剪协议 | 可重建缓存也要自行处理断电、尾部截断和跨版本读写，形成第二套存储系统。 | 用户索引改用 SQLite 批事务保存目录项与已持久化代次。重启仍逐目录核对进程退出期间的真实变化。 |
| §8–10 的查询代次和稳定 ID | 查询发出后，可能正好移除了根，或把同名文件换成了另一个对象。旧结果的序号可以合法，操作仍会错。 | 添加可见范围版本，撤权先屏蔽正在展示的行。目录项 ID、路径修订和对象身份分别校验。 |
| §5、§10 的“码点”和折叠键 | 完整折叠会改变长度。`ß` 折叠成 `ss`，通配符若在折叠结果上计数就会错。 | 定义 `?` 消耗一个 NFC 后的原始码点，字面量按所选模式折叠匹配。加入中文短词、折叠扩展和非法 UTF-8 样本。 |
| §9、§13、§15 的 185.5 MiB 估算 | 原预算距 200 MiB 约余 14.5 MiB。引入数据库页缓存、保留旧视图或借用常驻服务都可能改变实际成本。 | 实报整个客户端 PSS、峰值及服务资源增量，另列内核监听数。先测 Qt 原生列表，只有超预算才做滑动窗口。 |
| §14、§16、§20 的镜像与配套件 | 原稿引用了 UI、脚本和真值表，本次附件仅有规格书。参考桌面和虚拟语料也不能替代单位办公机。 | 列出待接入资产、同机对照方法、首版发布门槛和每阶段可交付证据，去掉容易被当作当前执行任务的提示词。 |

## 开发入口

获取代码后可在项目目录按对应版本的验证记录构建。

```sh
git clone https://github.com/skyjt/SlothFind.git
cd SlothFind
```

第一组验证只需一个合成办公目录。输入“报告”找到两个同名文件，定位其中一个，复制并在 DDE 粘贴。再把选中的文件替换为同名新文件，确认旧选择已经失效。随后用百万条固定语料和同盘真实文件树分别核验引擎与桌面。M0 完成后记录选定后端、依据和可以省掉的代码。规格书给出功能优先级、性能口径和 M0–M4 发布条件，仓库准则用于后续开发。[产品与技术设计规格书](docs/SlothFind-UOS20-产品与技术设计规格书.md) · [项目开发准则](AGENTS.md)

早期选型已验证 SQLite 3.53.1 的 FTS5 中文短词行为、原始字节保存和未提交事务的恢复。各开发版的构建环境、桌面实测和目标机验收进度见规格书第 20 节。[开发版验证记录索引](docs/SlothFind-UOS20-产品与技术设计规格书.md)
