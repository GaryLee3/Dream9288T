# Dream9288T 双平台发布

每次功能升级都应同时生成 Windows 与 macOS 包，二者使用同一份 `c33emu`、网页资源和 NAND 基线。

## Windows

在 Windows + Visual Studio Build Tools 环境执行：

```powershell
.\tools\release\build_windows_bundle.ps1 `
  -Python C:\Path\To\python.exe `
  -Nand .\tools\nand\stage\9288t_no_music_try_zero50.bin
```

输出为 `release\Dream9288T-Windows.zip`。主界面和 FAT16 文件管理器都是原生 Win32
窗口，不需要浏览器或本机 HTTP 服务。文件管理期间模拟器暂停，关闭后自动恢复，避免同时写 NAND。

## macOS

由于 PyInstaller 必须在目标操作系统上构建对应的应用包，macOS 包需在 Mac 上执行：

```bash
bash ./tools/release/build_macos_release.sh \
  ./tools/nand/stage/9288t_no_music_try_zero50.bin \
  ./release
```

脚本编译 macOS 版 `c33emu`，使用系统 WebKit 窗口封装预览与 FAT16 文件管理，输出：

- `release/Dream9288T.app`
- `release/Dream9288T-macOS-arm64.zip` 或 `Dream9288T-macOS-x86_64.zip`

Intel 与 Apple Silicon 应分别在相应架构的 Mac 构建；发布页需同时保留架构后缀，避免用户下载错误版本。

## 发布检查

两边都要确认：

1. 原始固件开机流程未被跳过；
2. LCD 使用 240×160 的整数倍缩放；
3. 键盘在 60 FPS、窗口缩放和 CPU 监视开关时无闪烁、无残影；
4. FAT16 可列出、导入、导出、新建、改名与删除；
5. 文件管理打开时模拟器停止，关闭后恢复；
6. 退出后没有遗留模拟器、文件管理器或监听端口。
