# SlothFind 开发与选型

[返回首页](../README.md) · [开发约定](../AGENTS.md) · [产品规格与历次验证](SlothFind-UOS20-产品与技术设计规格书.md) · [Beta 验证记录](BETA-VERIFICATION.md) · [dev11 对照记录](UOS20-amd64-dev11-验证.md)

<a id="发布-beta-版"></a>

## 发布正式版和 Beta 版

每次发版都要在 [GitHub Releases](https://github.com/skyjt/SlothFind/releases) 新增对应版本。正式版标为 Latest，Beta 版标为预发布并保留原有 Latest。安装包、校验文件、实机样本和完整 ZIP 由 [GitHub Actions](../.github/workflows/beta-release.yml) 构建并上传。请勿把本地构建产物提交到 `dist/` 或源码分支。

1. 在 [CMakeLists.txt](../CMakeLists.txt) 设置项目版本。发布正式版时将 `SLOTHFIND_BETA_REV` 留空，发布 Beta 时填入正整数。同步使用指南、实机用例和版本说明。把已验证的源码推到 `main`。
2. 如需试跑，在 [Release](https://github.com/skyjt/SlothFind/actions/workflows/beta-release.yml) 选 `main` 手动运行，留空 `release_tag`。试跑仅保留 7 天的临时产物。
3. 在已核对的提交上创建带说明的标签，只推这一个标签。正式版 `1.1.0` 用标签 `v1.1.0`，DEB 版本为 `1.1.0`，可从 `1.0.0` 和 `1.0.1~beta1` 升级。Beta 版 `1.0.1-beta.1` 用标签 `v1.0.1-beta.1`。构建脚本会拒绝与源码版本不符的标签。注释用作发布说明，写明用户可见的变化、升级注意事项、下载链接和验证范围。下面的命令只用于尚未发布的新版本。先用当前源码构建 CLI，准备好本版说明文件。保留 `--cleanup=whitespace`，以免 Git 删除以 `#` 开头的 Markdown 标题。

```sh
tag="v$(build/slothfind-cli --version | cut -d ' ' -f2)"
git tag -a "$tag" --cleanup=whitespace -F build/release-notes.md
git push origin "refs/tags/$tag"
```

4. 检查工作流状态、标签提交、Latest 或预发布标记和发布说明。下载 3 份附件及其校验文件，核对各自的 SHA-256、完整 ZIP 内的 DEB 和单独下载的 DEB，以及运行版本。验证通过后更新首页的下载、实测和回退链接，交付时附 Release 和提交链接。

依赖下载等临时故障可在同一标签上重跑。若发布脚本需要修正，先将修正合入 `main`，再从 `main` 手动运行，在 `release_tag` 填入还未发布的原标签。工作流只构建该标签指向的源码，发布前重新核对提交。已发布的标签和附件保持不变。

[构建镜像](../packaging/release.Dockerfile)使用 Debian 10 amd64 参考环境。安装工具链后，普通用户在断网环境编译并运行全部 8 组 CTest。脚本检查 ABI、标签、DEB、GUI、CLI 和样本查询。只有标签对应的发布任务能写入 Release。可在仓库根目录用 Docker BuildKit 复测，产物只写入本地忽略目录。省略 `--build-arg` 可按当前源码版本试跑。

```sh
docker build --platform linux/amd64 -f packaging/release.Dockerfile \
  --build-arg RELEASE_TAG=v1.1.0 --output type=local,dest=build/packages .
(cd build/packages && sha256sum -c ./*.sha256)
```

## 在旧版 amd64 环境构建

参考环境为 Debian 10、GCC 8.3、CMake 3.13 和 Qt 5.11.3。需要 C++17、pkg-config、Qt 5 开发包（含 Qt Test）、GLib、SQLite 3、XCB 和 xcb-keysyms 的头文件与库。使用系统运行库和通用 x86-64 指令集。构建新包前核对目标系统能提供的 ABI。

完整测试还需要 Python 3、dbus-run-session、Xvfb、xauth、xdotool、xclip、Openbox、xmessage 和 xprop。用普通用户运行。打包需要 dpkg-dev 和 binutils，建议安装 desktop-file-utils。以下命令在仓库根目录执行，输出留在 build 目录。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -- -j4
(cd build && ctest --output-on-failure)
tools/package-dev.sh build build/packages
python3 tools/make-beta-kit.py build/slothfind-cli build/packages/SlothFind-1.1.0-tests.zip
```

核对 CTest 实际运行 8 项。缺少 X11 工具时，CMake 会跳过相应测试。测试包生成器会解压并核对样本查询及同名文件。发布前用最终 DEB 中的 CLI 再跑一次，核对 [实机用例](BETA-TESTS.md) 和 [界面实测](BETA-UI.md)。

`slothfind --show` 唤回已运行的窗口。`slothfind-cli --root 范围 --null 报告` 输出以 NUL 分隔的路径。显式指定根目录时仍应用用户已保存的排除目录，`--exclude` 增加本次排除项。用独立的 XDG_CONFIG_HOME 和 XDG_CACHE_HOME 运行合成样本，避免读写个人设置和缓存。

### 复测 CPU 与查询

[1.0.0 百万项实测](PERFORMANCE.md)记录了测试环境、样本、查询结果和复测命令。下文还包含需要同时核对各列排序时使用的 `--list-orders` 配置。

[Beta 4 测量与边界](BETA4.md)包含同机对照和测试数据。名称匹配通过 Linux 的 CPU 亲和掩码读取当前线程可用的逻辑处理器数。至少 4 个逻辑线程且有 262,144 项时才会分段。每段至少 131,072 项，最多用逻辑线程数的一半，单次查询总共最多 4 个线程，包含发起搜索的工作线程。专用线程池忙时，未分配的区间由原线程处理。读取失败、较小目录和少于 4 个可用线程的设备均保留串行路径。目录扫描和缓存写入不增加线程。

在测试机选实际可用的 CPU 编号。例如先用 `taskset -c 0-2 build/slothfind-core-test parallelNameRanges`，再给 4 个和 8 个可用逻辑线程复测。该用例覆盖 524,301 行、跨块字符、增量片段、取消后重新搜索和精确顺序。窗口基准使用新建的百万项测试树。请预留至少 100 万个可用 inode，在独立的临时目录运行。

```sh
cmake --build build --target slothfind-frame-bench
work=$(mktemp -d)
export XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache"
python3 tools/make-corpus.py "$work/tree" "$work/manifest.json" --groups 1000 --list-orders
for mode in engine desktop
do
    taskset -c 0-3 build/slothfind-frame-bench "$mode" "$work/tree" "$work/manifest.json" 3 > "$work/$mode.jsonl"
    python3 tools/check-results.py "$work/manifest.json" "$work/$mode.jsonl" --rounds 3
done
```

按[规格第 15 节](SlothFind-UOS20-产品与技术设计规格书.md)的口径在真实桌面测量。各版使用独立缓存。计时前确认目录树就绪，避免多个大索引同时占用同账号的监听配额。限速和线程数模拟只用于比较变化方向。

### 复测列表排序与滚动

复用上节带 `--list-orders` 的百万项测试树和环境变量，在真实 X11 桌面按以下方式复测。请勿并行运行两个版本。两版使用相同的基准程序和字体，逐次比对八种完整顺序。详见 [Beta 5 验证记录](BETA5.md)。

```sh
cmake --build build --target slothfind-list-bench
build/slothfind-list-bench "$work/tree" "$work/manifest.json" 5 30 --live-selection --idle > "$work/list.jsonl"
python3 tools/check-list-results.py "$work/manifest.json" "$work/list.jsonl" --rounds 5
```

`gui_cpu_us` 记录滚动循环中界面线程消耗的 CPU 微秒数，含事件处理。帧间隔用实际经过时间计算。`visible_cpu_us` 和 `resident_cpu_us` 分别统计窗口显示和隐藏后 60 秒内的进程 CPU 时间。正式验收还要按规格延长空闲测量。窄列、字体变化、缩放及同名文件定位见实机用例第 21、22 项。

### 复测磁盘访问

以普通用户运行 `python3 tools/bench-cache-io.py 旧版程序路径 build/slothfind`。测试需要 Linux、strace 与 Qt 5 离屏插件。默认在临时目录生成 10 万项树，为每个版本分别建库和重启，按顺序输出 JSONL。按文件名核对同一文件的最后一次写入，再独立遍历验证最终数据库内容。仅比较逻辑读写请求量，设备测试步骤见 [Beta 2 验证记录](BETA-HDD.md)。

### 复测目录改名和扫描

在专用的本地测试目录运行，预留至少 110 万个可用 inode 和足够的监听配额。下列命令使用新的临时目录，保留生成的测试树供后续对账。请在同一个终端操作，避免将个人目录作为测试根。

```sh
cmake --build build --target slothfind-directory-bench
cmake --build build --target slothfind-scan-bench
work=$(mktemp -d)
export XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache"
python3 tools/make-corpus.py "$work/tree" "$work/manifest.json" --groups 1000 --list-orders
for count in 20 1000 20000
do
    build/slothfind-directory-bench "$work/tree" 1000000 "$count" 5
done
build/slothfind-directory-bench "$work/tree" 1000000 20000 5 --mixed
for state in visible hidden typing
do
    QT_QPA_PLATFORM=offscreen build/slothfind-scan-bench "$work/tree" 1000000 "$state"
done
```

目录基准在测试根内新建临时目录，在两条路径之间反复改名，保留上一份内存快照，单独计时更新及同步缓存，最后核对缓存。加 `--mixed` 时，名称会分散在既有结果中。扫描基准用独立进程测量窗口显示、隐藏和每 75 ms 修改一次搜索词时，到完整监听的耗时与进程 CPU 时间。对照前先用两版都能读取的缓存预热，实测口径见 [Beta 3 验证记录](BETA3.md)。

## 设计资料

[Qt 5.11 落地规格](../design/DESIGN.md) · [Stitch 12 屏清单](../design/stitch/manifest.json) · [分层设计稿](../design/SlothFind-钴蓝版.fig) · [离线交互原型](../design/SlothFind-桌面交互原型.html) · [浅色稿](../design/SlothFind-主窗口.png) · [深色稿](../design/SlothFind-深色主窗口.png)

## 架构结论

**建议保留 Qt 5 原生前端，优先复用办公机已有的文件名索引。现有索引达不到首版要求时，再自建用户索引。** 项目自己的价值在中文查询的确定含义、结果可信度和与 UOS 桌面环境（DDE）文件管理器的配合。查找过程中遇到的事务恢复、字符折叠、拖放和文件传输，都有成熟实现可以承担。

| 路线 | 可以省下什么 | 何时采用 |
| --- | --- | --- |
| Qt 5 前端接目标机已有索引 | 省下遍历、挂监听、写缓存及退出后追赶的整套实现 | M0 优先验证系统候选。普通用户能取得完整候选、可靠识别覆盖状态，在指定目录、权限、中文与时延测试均通过时采用。同一组合只接入通过的一种。 |
| Qt 5 前端接 SlothFind 用户索引 | 复用系统库和桌面协议，自己负责目录项身份、事件对账及查询语义 | 系统接口缺失、读不到完整候选、无法识别覆盖缺口或实测超预算时采用。基线为 Linux inotify、单写者、紧凑只读内存视图、SQLite 事务缓存。 |
| 以 FSearch 成品为基础适配 | 若成品已满足需求，可一并复用查询器、窗口、列表和索引 | 若项目愿意采用 GTK 3 及相应 GPL 分发方式，可凭实机对照和需要长期维护的补丁清单另作产品决定。现阶段沿用原规格的 Qt 5 路线。 |

当前版本使用普通用户级 Linux inotify 和系统 SQLite 3。首次启动从所选目录建立索引。下次启动利用缓存定位候选项，按当前文件系统的身份与权限恢复结果。磁盘空间不足时显示“仅内存运行”，搜索和实时更新继续可用。UOS 办公镜像的系统索引复用评估和 DDE 验收需要目标机实测。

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

## 项目准则

1. **结果和操作都要正确。** 验收同时核对完整命中集合、排序和用户实际操作的文件。同名替换后，旧选择立即失效。覆盖不全时，零结果显示“已收录范围内无匹配”。
2. **优先复用已有索引。** 先测办公镜像已有的索引和成熟成品。能满足要求的层直接复用，记录可以省掉的模块及仍需在本项目验收的行为。每个受支持组合只维护一种主索引来源。
3. **普通用户、本地、离线。** 默认只索引本地主目录的名称和必要属性。搜索词与完整路径留在本机，诊断用合成样本。安装沿用单位现有签名策略，运行沿用当前用户权限和监听配额。
4. **分别计量查询和后台开销。** GUI 线程处理输入与绘制，索引由事件驱动。百万条上的引擎、正确首屏、增量延迟、内存和空闲 CPU 分项计量，任何一项都能单独暴露回归。
5. **桌面操作以用户看到的结果验收。** 定位要在正确父目录选中目标，复制要在 DDE 实际粘贴出正确文件。覆盖范围、操作降级和失败原因在界面可见。
6. **UOS 20 amd64 是首批发布的硬性门槛。** 按实际办公镜像构建号和桌面会话声明支持，保留同机样本与原始结果。新增依赖记录具体版本、许可、离线来源和退出办法。通过、失败、降级、未测分别如实填写。

[界面设计](../design/DESIGN.md) · [实机测试](BETA-TESTS.md)
