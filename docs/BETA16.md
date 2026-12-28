# 树懒查找 1.0 Beta 16 · 躲在文件夹里的树懒

| [Beta 15](BETA15.md) | Beta 16 |
| :---: | :---: |
| ![戴着放大镜的树懒](images/beta15-logo.png) | ![一只树懒歪着头从蓝色文件夹里探出来，爪子搭在袋口](../assets/slothfind.png) |

这次把放大镜换成了蓝色文件夹。树懒歪着脑袋，扒着袋口往外看，身后还露出一角黄纸。文件夹的前沿斜向上扬，刚好衬出它的笑脸。

## 六个尺寸

| 16 px | 20 px | 24 px | 32 px | 48 px | 128 px |
| :---: | :---: | :---: | :---: | :---: | :---: |
| ![16](../assets/slothfind-16.png) | ![20](../assets/slothfind-20.png) | ![24](../assets/slothfind-24.png) | ![32](../assets/slothfind-32.png) | ![48](../assets/slothfind-48.png) | ![128](../assets/slothfind.png) |

16、20、24 像素共用[单独绘制的小图标](../assets/slothfind-small.svg)。眼睛画得更大，笑弧更粗，省略了爪尖和折角。32、48、128 像素使用[标准图稿](../assets/slothfind.svg)，能看清翘起的发梢、爪尖和纸页折角。

## 菜单栏

![浅色菜单栏](images/beta16-menu.png)

![深色菜单栏](images/beta16-menu-dark.png)

[浅色主窗口](images/beta16-main.png) · [深色主窗口](images/beta16-dark.png) · [125% 缩放](images/beta16-menu-125.png) · [200% 缩放](images/beta16-menu-200.png)

## 确认升级

安装前按 **Ctrl+Q** 完全退出旧版。重新启动后，在「帮助 → 关于 SlothFind」核对新图标和版本号 `1.0.0-beta.16`。升级无需清理索引。

| 浅色 | 深色 |
| --- | --- |
| ![浅色关于窗口](images/beta16-about.png) | ![深色关于窗口](images/beta16-about-dark.png) |

## 验证范围

截图来自 Debian 10 amd64 上的 Qt 5.11.3 窗口，使用 Xvfb、Openbox 和独立生成的办公文件样本。[图标导出记录](https://github.com/skyjt/SlothFind/actions/runs/52293293989) · [窗口截图和构建测试](https://github.com/skyjt/SlothFind/actions/runs/52293442241)

- 桌面测试新增了六张图标的尺寸、四角透明度和中心不透明度检查。截图时还逐张比对了 Qt 内置资源和源文件。菜单栏图标在 100%、125%、200% 缩放下分别占 20、25、40 个物理像素。
- 8 组自动测试通过。打包时逐一核对了 hicolor 主题目录下的图标和源码中的六张 PNG。

## 发布包复核

[正式构建](https://github.com/skyjt/SlothFind/actions/runs/52293963212)完成后，重新下载了 [Beta 16](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.16) 的六个附件。三组 SHA-256 均通过，完整试用包中的 DEB 与单独下载的安装包一致。启动器入口使用 slothfind，安装包内的六张图标分别与该版本源码逐字节一致。

在断网的 Debian 10 容器内从 Beta 15 升级到 Beta 16，并回退到 Beta 15。安装包的版本、文件权限恢复和样本查询均通过[下载复测](https://github.com/skyjt/SlothFind/actions/runs/52294492535)。

[首次 Chrome 测试](https://github.com/skyjt/SlothFind/actions/runs/52294031343)中，前两次拖动分别收到 1 个和 3 个文件，第三次未在 5 秒内检测到网页标题更新。随后使用同一安装包和原测试脚本，在两个全新的 Chrome 配置中各跑一轮。两轮中，普通拖动、按 Ctrl 拖动、再普通拖动分别收到 1、3、1 个文件。首次超时原因未确定。

UOS 20 实机、DDE 启动器与系统托盘的显示效果仍待[实机验证](BETA-TESTS.md)。
