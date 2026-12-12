# SlothFind dev6 云端验证记录

## 本地索引缓存

开发参考环境为 Debian 10 amd64、GCC 8.3、Qt 5.11.3、glibc 2.28、SQLite 3.27.2。程序直接使用系统 SQLite C API，SQLite 核心为公有领域。开发使用同架构的 libsqlite3-dev，部署从发行版的离线包源提供 libsqlite3-0。目标 UOS 20 构建号、依赖及 DDE 会话留到功能完善后的实机验收。[SQLite 许可](https://www.sqlite.org/copyright.html)

数据库位于普通用户的 XDG_CACHE_HOME/slothfind/index.db，未设置 XDG_CACHE_HOME 时使用 ~/.cache。目录权限 0700，文件权限 0600。缓存记录范围摘要、格式版本、已提交代次、原始文件名字节和文件身份。完整对账逐目录比较，普通文件事件只更新涉及的名称及父目录属性。关闭索引范围或修改排除项会清除旧范围的数据库及日志。

在普通用户下运行 CTest 的 index_cache。测试覆盖了无效 UTF-8 文件名、中文子串、普通事件增量、相同快照重复保存、双写者互斥、目录与文件权限、同名替换、不可列举父目录、符号链接和范围收缩。写入中强制终止子进程后，重启能读到上一次完整提交的代次，随后能从真实目录恢复。向独立测试库写入损坏内容后也能重建。

## 重启与实时更新

桌面启动时并行执行两项工作。后台重新遍历包含目录并建立 inotify 监听。窗口从上次完整提交的索引中挑选当前查询的候选项，逐段打开目录，核对设备、inode 和列举权限，再从文件系统读取当前名称和属性。候选所在目录也会读取少量相邻项目，以发现退出期间的改名或新建。文件名匹配、类型和排序共用 GUI 与 CLI 的查询器。

“已核验 N 项结果”表示这些匹配项现在就能选择和操作，其余目录继续校验。搜索词或范围改变会取消过时的预查。目录或文件在显示期间变化会撤下受影响的预查结果。没有可提前显示的匹配时，窗口持续显示校验进度，直到完整扫描决定最终结果。

后台写者最多保留一个待写快照和一批合并的变更。普通文件按路径增量提交，目录结构变化、事件积压或恢复写入时从完整内存快照对账。数据库不可写时界面提示“仅内存运行”，实时搜索继续工作。下次有更新或按 F5 校验时会重试。

Qt 窗口测试检查了退出期间的新建、改名、删除和撤权，也检查了写者锁不可用时仍可搜索。X11 测试在两个独立桌面进程间更改真实文件，重启后从列表全选并复制绝对路径，与预期集合核对。原有排序、列宽、快捷键、托盘、拖放和 CLI 回归一起执行。

## 百万真实文件

同一云端 amd64 实例、同一普通用户、同一棵目录，使用旧版 Release 工具链分别构建 dev5 和 dev6。样本含 1,000 个目录，每目录 1,000 个真实文件。查询“独有验收”只命中 d0997 下的“远端季度报告-独有验收.pdf”。每个样本都创建新的 Qt 桌面进程，从父进程启动计时，到表格模型显示正确文件为止。首次命中试验使用 offscreen QPA，另在原生 X11 窗口验证操作。

| 场景 | 次数 | 中位数 | P95 | 最大值 |
| --- | ---: | ---: | ---: | ---: |
| dev5 首批可查，需完成遍历 | 6 | 4.087 s | 4.469 s | 4.469 s |
| dev6 已有索引，首批已核验命中 | 30 | 145 ms | 218 ms | 233 ms |
| dev6 逐次逐出数据库页后，首批已核验命中 | 10 | 159 ms | 223 ms | 223 ms |
| dev6 已有索引，整个目录核验并完成查询 | 6 | 4.027 s | 4.230 s | 4.230 s |

30 次常规重启都在完整扫描结束前显示了正确命中。逐出数据库页的 10 次试验在启动前由 mincore 确认该测试库驻留页数为 0，操作系统的目录元数据缓存仍保留。首次没有索引时，桌面在 4.679 秒显示结果，6.870 秒观察到首个完整事务已提交。首次建库从结果可用到提交约 2.19 秒。百万项测试库约 81 MiB。

X11 窗口中连续输入两次不同的查询，再用键盘选行复制。启动进程后 573 毫秒，剪贴板中已经是第二次查询对应的真实绝对路径。独立核验器用 Python 的 scandir 和 lstat 语义遍历，再分别与桌面快照和已提交的 SQLite 记录逐项比较。三方均为 1,001,000 项，原始路径、设备、inode、类型和模式、大小、mtime 秒及 ctime 秒和纳秒的差异为 0。SQLite quick_check 通过。[桌面基准入口](../tools/bench-restart.cpp) · [独立核验器](../tools/verify-restart.py)

## 资源与落盘

首批命中即退出的 30 次重启，采样峰值 PSS 最大约 61 MiB。完整扫描期间的采样峰值在 dev5 约 339 MiB，在 dev6 约 350 MiB。样本每 50 毫秒读取进程 smaps_rollup。在百万项库完成增删改名后，后台静置 60 秒，用户态与内核态 CPU 合计增加 0 个时钟滴答，写调用和写入字节均增加 0，代次保持不变。60 秒末 PSS 约 327 MiB，仍高于 200 MiB 的稳态目标。

在同一百万项库观察 SQLite 触发器及代次，每次操作都提交 1 批。新建更新 2 条记录，改名更新 2 条并删除旧名 1 条，删除更新父目录 1 条并删除文件 1 条。另在小目录用 strace 观测，三种操作各有 4 次成功的 fsync 或 fdatasync 调用，数据库使用 DELETE 回滚日志和 FULL 同步。

在单独的 1 MiB 临时文件系统中填充空间，实际触发 SQLite 磁盘满。窗口提示“缓存磁盘空间不足”，内存搜索保留全部 5,000 项，随后新建第 5,001 项也自动出现。释放空间并重新校验后，窗口显示 5,001 项，重建后的数据库能查到新增文件。

## 安装、升级与复测

在两个全新且禁用网络的 Debian 10 amd64 容器中，分别验证直接安装 dev6、先安装 dev5 再升级到 dev6。仅从本地介质提供运行库。升级前后的范围、主题、快捷键、四列宽度配置和用户样本 SHA-256 相同。两种安装均以普通用户启动桌面和 CLI，实际建立缓存、从第二进程唤起，退出后改名再启动，数据库只保留新名。两套环境的 dpkg --audit 均通过。[amd64 开发包](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev6_amd64.deb) · [SHA-256](https://github.com/skyjt/SlothFind/raw/07403d01f57c0fd77f42fb7cf319fc5a3473d10becd4b348cdeaa9c186375199/dist/slothfind_0.1.0~dev6_amd64.deb.sha256)

GUI 链接系统 libsqlite3-0，包声明 SQLite ≥ 3.8.2 以支持 WITHOUT ROWID。GUI 与 CLI 都按通用 x86-64 构建。ELF 审核得到的最高版本符号为 GLIBC_2.14、GLIBCXX_3.4.14、CXXABI_1.3.9、Qt_5.11。云端 Debian 10 上 8 组 CTest 全部通过。UOS 20 amd64 指定构建号、实际 DDE 会话和办公磁盘的表现留到功能完善后的实机验收。

~~~sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j 4
(cd build && ctest --output-on-failure)
cmake --build build --target slothfind-restart-bench -j 4
tools/package-dev.sh build build/packages
~~~

性能复测时给测试用户单独设置 XDG_CONFIG_HOME 和 XDG_CACHE_HOME。使用同一测试树，先以 full 模式生成缓存，之后每次单独启动 first 或 full。最后用 full 模式导出清单。下列变量指向合成测试树、其中唯一的查询和预期文件名，以及树外的临时清单。

~~~sh
QT_QPA_PLATFORM=offscreen build/slothfind-restart-bench "$tree" "$query" "$expected" full "$manifest"
python3 tools/verify-restart.py "$tree" "$XDG_CACHE_HOME/slothfind/index.db" "$manifest"
~~~
