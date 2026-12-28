# 树懒查找 1.0 Beta 15 · 新图标

| Beta 14 | Beta 15 |
| :---: | :---: |
| ![旧图标，蓝底与两道速度线](images/beta14-logo.png) | ![新图标，眼前有青绿色放大镜的微笑树懒](../assets/slothfind.png) |

蓝色底和树懒保留下来。脸部更宽，眼斑沿脸颊展开，嘴角微微上扬。原来左上角的速度线缩小后很难辨认，现在改用眼前的一枚放大镜表示“查找”。

## 六个尺寸

| 16 px | 20 px | 24 px | 32 px | 48 px | 128 px |
| :---: | :---: | :---: | :---: | :---: | :---: |
| ![16](../assets/slothfind-16.png) | ![20](../assets/slothfind-20.png) | ![24](../assets/slothfind-24.png) | ![32](../assets/slothfind-32.png) | ![48](../assets/slothfind-48.png) | ![128](../assets/slothfind.png) |

16、20、24 像素使用[小尺寸图稿](../assets/slothfind-small.svg)，用白点表现眼睛，加粗镜圈。32、48、128 像素使用[标准图稿](../assets/slothfind.svg)，保留瞳孔、眼神光和蓝色渐变。程序和桌面主题使用同一组 PNG。

## 菜单栏

![浅色主窗口顶部](images/beta15-menu.png)

![深色主窗口顶部](images/beta15-menu-dark.png)

[浅色主窗口](images/beta15-main.png) · [深色主窗口](images/beta15-dark.png) · [125% 缩放](images/beta15-menu-125.png) · [200% 缩放](images/beta15-menu-200.png)

## 确认升级

安装前请按 **Ctrl+Q** 完全退出旧进程。重新启动后，在「帮助 → 关于」核对图标和版本号 `1.0.0-beta.15`。升级不需要清除索引。

| 浅色 | 深色 |
| --- | --- |
| ![浅色关于窗口](images/beta15-about.png) | ![深色关于窗口](images/beta15-about-dark.png) |

## 验证范围

以上截图来自运行中的 Qt 窗口，使用单独构造的办公文件样本。参考环境为 Debian 10 amd64、Qt 5.11.3、Xvfb 和 Openbox。[图标导出记录](https://github.com/skyjt/SlothFind/actions/runs/52290192960) · [窗口截图和构建测试](https://github.com/skyjt/SlothFind/actions/runs/52290404449)

- 六张图标的尺寸、透明角、中心不透明度及 Qt 资源与源文件的一致性均已核对。菜单栏图标在 100%、125%、200% 缩放下分别使用 20、25、40 个物理像素。
- 8 组自动测试通过。打包流程新增逐文件比对，确认桌面图标主题 hicolor 中的六张 PNG 和源码一致。

## 发布包复核

[正式构建](https://github.com/skyjt/SlothFind/actions/runs/52290971857)完成后，重新下载了 [Beta 15](https://github.com/skyjt/SlothFind/releases/tag/v1.0.0-beta.15) 的六个附件。三组 SHA-256 均通过，完整试用包中的 DEB 与单独下载的安装包一致。启动器入口使用 slothfind，安装包内的六张图标分别与该版本源码逐字节一致。

在断网的 Debian 10 容器内从 Beta 14 升级到 Beta 15，并回退到 Beta 14。安装包的版本、样本查询和本地网页拖放均通过[下载复测](https://github.com/skyjt/SlothFind/actions/runs/52291049098)。

UOS 20 实机、DDE 启动器与系统托盘的显示效果仍待[实机验证](BETA-TESTS.md)。
