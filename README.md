# reDiamondRush

《Diamond Rush》的 Windows 原生移植，用 C++20 编写，使用从 诺基亚X3-00 提取的 JAR 包（diamond_CRNOOVI.jar）解包的关卡、像素画和音频资源。项目对照原版还原推石解谜、Boss 战、世界地图和过关动画。

## 在 Windows 上运行

1. 找到已编译的 `diamond_rush_win.exe`。如果手头只有源码，请先[从源码构建](#从源码构建)。
2. 将原版 JAR 的内容完整解包到 EXE 同目录下的 `resources/`。解包后，`mc`、`lang.xx` 等文件应直接位于 `resources/` 下。此仓库不附带原版资源。
3. 双击 `diamond_rush_win.exe`。

程序按以下优先级查找资源目录：启动参数 `--resources <目录>`、`DIAMOND_RUSH_RESOURCES` 环境变量、EXE 同级的 `resources/`。Debug 版在开发时还会向上查找父目录中的 `resources/`。

## 从源码构建

需要 Windows x64、Visual Studio 的「使用 C++ 的桌面开发」工作负载，以及 CMake 3.24 或更高版本（可使用 Visual Studio 自带的 CMake）。项目通过 CMake 生成 Visual Studio 工程，不需要手工准备 `.sln`。

构建脚本会自动查找 Visual Studio 和 CMake。在仓库根目录打开 PowerShell，执行以下命令构建 Release 版。

```powershell
.\build-win.ps1 -Configuration Release
```

Release 程序输出到 `bin/windows-x64/Release/diamond_rush_win.exe`。直接运行 `.\build-win.ps1` 会构建 Debug 版，程序输出到 `bin/windows-x64/Debug/diamond_rush_win.exe`。

## 键盘操作

| 操作 | 按键 |
| --- | --- |
| 移动、切换选项 | 方向键或 `2`、`4`、`6`、`8` |
| 确认、使用道具、推进对白 | `Enter`、`Space`、`Z`、`X` 或 `5` |
| 暂停、返回、跳过对白 | `Esc` |

Debug 和 Release 都可从窗口顶部的「设置」菜单切换 `Wide View`。Debug 版还可在关卡调试面板中切换；启用后状态栏显示在右侧，游戏区域会显示更多地块。Wide View 仅在关卡游戏和暂停画面生效。

## 存档

Windows 下的进度保存在 EXE 同级的 `save/diamond_rush.sav`。例如，Release 版的路径是 `bin/windows-x64/Release/save/diamond_rush.sav`；Debug 和 Release 版各自使用 EXE 所在目录下的 `save/`。声音、语言等偏好设置也保存在该目录的 `preferences.bin` 中。

存档文件沿用原版 `DiamondRush` RMS 存储中第 1 条记录的数据布局。迁移原版进度需要先提取这条记录；当前不能直接读取或写回完整的 `.rms` 文件。

