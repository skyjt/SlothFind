# SlothFind 0.1.0~dev1 · UOS 20 amd64 开发验证

**首批发布目标是统信桌面 UOS 20 amd64。** 本版已在旧版 amd64 用户空间完成构建、桌面操作与离线安装验证。截至 2026-12-10，目标办公机的 UOS 构建号及 DDE 会话仍待取得，正式兼容性验收保持开放。[开发包](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev1_amd64.deb) · [校验文件](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev1_amd64.deb.sha256) · [Qt 窗口实测截图](images/SlothFind-开发版主窗口.png)

## 安装与使用

把开发包和校验文件放在同一目录，运行下面的命令核对传输完整性。该开发包未经单位签名。目标机按单位原有安装策略使用软件包安装器，缺少的系统依赖由同一版本的 UOS 软件源或单位离线介质提供。

```sh
sha256sum -c slothfind_0.1.0~dev1_amd64.deb.sha256
```

在启动器打开「SlothFind 树懒查找」，选择要查找的本地目录。输入 `报告 ext:pdf`，按 ↓ 进入结果列表。Enter 打开，Ctrl+Enter 在父目录选中目标，Ctrl+C 复制文件引用，Ctrl+Shift+C 复制绝对路径。文件在选择后发生替换时，窗口提示刷新并重新选择。F5 重新读取目录，右下角显示覆盖情况及失败原因。

命令行与窗口共用查询核心。将示例目录换为本机实际路径。默认每行输出一个便于阅读的路径，`--null` 使用 NUL 分隔并保留原始文件名字节。

```sh
slothfind --root "$HOME/文档"
slothfind-cli --root "$HOME/文档" '报告 ext:pdf'
slothfind-cli --root "$HOME/文档" --type folder '项目'
```

## 实现与依赖

| 层 | 本版实现与约束 |
| --- | --- |
| 目录数据 | 用户选择一个本地根，后台建立内存快照，跳过隐藏项、其他挂载点与排除目录。保留原始名字和对象身份。选择新根时立即清空旧结果，执行动作前复核父目录链、权限及所选对象。 |
| 查询 | Qt 5 与 GLib 完成 Unicode 规范化、大小写折叠及中文短词匹配。建立快照时排好默认名称顺序。输入时只筛选快照，可取消旧查询。CLI 每次启动读取一次。 |
| 桌面 | 原生 Qt Widgets 提供钴蓝浅色和炭灰深色界面。Qt D-Bus 调用 FileManager1 定位，Qt 剪贴板提供文件 URI 和复制动作，系统默认应用负责打开。普通文档可直接打开，可执行项及符号链接由用户在文件管理器确认。 |
| 分发 | DEB 含两个 ELF、桌面启动项、图标、许可及只读探测脚本。动态链接系统 Qt 5、GLib、libc、libstdc++，使用系统 xdg-utils。Lucide 0.468.0 图形与 Feather 许可声明随包安装。 |

本版重启后重新读取目录，只保存用户确认可用的目录与外观。目录内容或权限的后台变化要到 F5 刷新后才反映到结果列表。实时索引、退出后恢复、托盘和向外拖放属于后续里程碑。M0 需在目标镜像比较可用的 Qt 5 文件名接口及现有索引，再确定主后端。[架构与后端选择](SlothFind-UOS20-产品与技术设计规格书.md) · [图标许可](../assets/Lucide-LICENSE.txt)

## 已执行的验证

| 项目 | 环境与结果 |
| --- | --- |
| 构建与 ABI | Debian 10 amd64 参考用户空间，GCC 8.3.0、CMake 3.13.4、Qt 5.11.3、GLib 2.58.3、glibc 2.28。Release 使用 `-march=x86-64 -mtune=generic`。DEB 架构为 `amd64`，两个 ELF 直接引用的最高版本标签均为 `GLIBC_2.14`、`GLIBCXX_3.4.14`、`CXXABI_1.3.9`、`Qt_5.11`。Qt 平台插件与完整系统依赖还须在目标镜像验证。 |
| 核心与真实文件树 | CTest 三组全部通过。覆盖短中文词、同名文件、Unicode 折叠和通配、非法 UTF-8、排除、路径替换、语法错误、排序。CLI 用独立的 `find -print0` 核对完整目录项。普通用户另测目录权限被撤销后拒绝旧选择。 |
| 键盘、外观和桌面协议 | 在独立 D-Bus 与 X11 会话测试了文件 URI、默认打开处理器、剪贴板、F5、600 像素窄窗口、深浅主题切换、首次取消范围及输入法预编辑事件。单独进程通过 xclip 读回文件 URI。Qt 5.11 的深色主窗口在 150% 缩放下捕获为 1440 × 728 像素。[深色实测截图](images/SlothFind-深色高分屏实测.png) |
| 文件管理器实际操作 | X11 普通用户会话，Thunar 1.8.4。在两个同名文件中选中第二个，Ctrl+Enter 后从文件管理器读回被选中项，绝对路径正确。在 SlothFind 按 Ctrl+C，到另一个 Thunar 窗口按 Ctrl+V，文件落盘，`cmp` 逐字节一致。文件名包含中文、空格、井号与百分号。 |
| 离线开发包 | 新建 Debian 10 amd64 容器，禁用网络，使用提前取得的参考系统运行库。安装实际 DEB 后，普通用户 CLI 命中指定中文文件，Qt 窗口用 offscreen 平台启动。同版本覆盖安装、卸载及保留原测试文件均通过。参考系统的依赖包仅用于实验。 |
| 查询耗时 | 同机 120 个目录、15,000 个文件，轮流查空串、「报」「报告」「验收」。预热 4 次后取 60 次的 P95。两轮测量中，预排默认顺序后为 1.23 和 1.92 毫秒，变更前分别为 8.76 和 13.45 毫秒。两版各轮累计命中数相同。此处只计内存查询，百万条数据、首次扫描及按键到可见首屏另行测量。 |

参考镜像为 `debian:buster-slim`，摘要 `sha256:bb3dc79fddbca7e8903248ab916bb775c96ec61014b3d02b4f06043b604726dc`。构建环境的 Qt 包版本为 `5.11.3+dfsg1-1+deb10u6`，glibc 为 `2.28-10+deb10u4`。离线安装的干净基础镜像带 glibc `2.28-10+deb10u3`。打包脚本按实际 ELF 生成系统依赖，用 `dpkg-deb -f 包文件 Depends` 可直接核对。[ABI 检查](../tools/check-abi.sh) · [打包脚本](../tools/package-dev.sh)

本次交付 DEB 的 SHA-256 为 `e91542f33b6225cd94db865b36524483cae6bc9e62a450ece43462dfe6c9664d`。桌面粘贴样本与源文件的 SHA-256 均为 `f08d6aca281fb761697b52e1f6c2a8903ad06af4430b25d9561a2cc3fd747aaa`。

## 在旧版工具链构建

开发包使用 C++17、CMake、pkg-config、qtbase5-dev、libglib2.0-dev、dpkg-dev 和 binutils。完整复跑自动化还需 Python 3、GNU find、Qt Test 与 dbus-run-session。X11 的跨进程测试另用 Xvfb、xclip 和窗口管理器。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --parallel 4
(cd build && LC_ALL=C.UTF-8 ctest --output-on-failure)
tools/package-dev.sh build build/packages
```

## UOS 20 amd64 正式发布前的实机验收

1. 在实际 DDE 登录会话以普通用户运行 `sh tools/probe-uos20.sh`。安装包内的路径为 `/usr/share/slothfind/probe-uos20.sh`。记录系统构建号、架构、运行库、文件管理器和索引候选。探测只采集版本及服务名，功能测试另记结果。
2. 以单位允许的安装方式在断网目标镜像完成安装、启动、升级和回退，核对实际依赖与签名策略。
3. 使用工作机输入法搜索两个同名中文文件。检查普通文档打开、DDE 定位选中与跨窗口粘贴，核对目标绝对路径及文件内容。再替换选中文件，确认旧操作被拒绝。检查实际缩放与系统外观。
4. 在同一镜像核对系统索引的覆盖范围、变化通知、权限和延迟，并完成百万条查询、首屏、内存与空闲 CPU 验收。将结果绑定到实际通过的构建号。
