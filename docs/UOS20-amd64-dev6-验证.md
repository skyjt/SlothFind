# SlothFind dev6 云端验证记录

## 本地索引缓存

开发参考环境为 Debian 10 amd64、GCC 8.3、Qt 5.11.3、glibc 2.28、SQLite 3.27.2。程序直接使用系统 SQLite C API，SQLite 核心为公有领域。开发使用同架构的 libsqlite3-dev，部署从发行版的离线包源提供 libsqlite3-0。目标 UOS 20 构建号、依赖及 DDE 会话留到功能完善后的实机验收。[SQLite 许可](https://www.sqlite.org/copyright.html)

数据库位于普通用户的 XDG_CACHE_HOME/slothfind/index.db，未设置 XDG_CACHE_HOME 时使用 ~/.cache。目录权限 0700，文件权限 0600。缓存记录范围摘要、格式版本、已提交代次、原始文件名字节和文件身份。完整对账逐目录比较，普通文件事件只更新涉及的名称及父目录属性。关闭索引范围或修改排除项会清除旧范围的数据库及日志。

在普通用户下运行 CTest 的 index_cache。测试覆盖了无效 UTF-8 文件名、中文子串、普通事件增量、相同快照重复保存、双写者互斥、目录与文件权限、同名替换、不可列举父目录、符号链接和范围收缩。写入中强制终止子进程后，重启能读到上一次完整提交的代次，随后能从真实目录恢复。向独立测试库写入损坏内容后也能重建。
