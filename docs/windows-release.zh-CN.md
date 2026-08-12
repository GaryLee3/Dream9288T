# Dream9288T 原生 Windows 版

## 构建

一条命令生成原生前端、模拟器、FAT16 管理组件和发布包：

```powershell
.\tools\release\build_windows_bundle.ps1 `
  -Python C:\Path\To\python.exe `
  -Nand .\tools\nand\stage\9288t_no_music_try_zero50.bin
```

输出内容：

- `release\Dream9288T\Dream9288T.exe`：原生 Win32 前端；
- `release\Dream9288T\Dream9288T-Files.exe`：按需启动的 FAT16 文件管理器；
- `release\Dream9288T\c33emu.exe`：S1C33 模拟器核心；
- `release\Dream9288T\bootstrap_rom.bin`：9288T 启动 ROM；
- `release\Dream9288T\data`：初始 NAND；
- `release\Dream9288T-Windows.zip`：可分发压缩包。

## 运行方式

双击 `Dream9288T.exe` 即可。程序直接创建 Win32 窗口，用 GDI 以 2 倍整数比例绘制
240×160、2bpp 液晶帧，并通过匿名管道与模拟器通信。正常模拟和文件管理都不启动 HTTP
服务。用户点击“文件管理”时会打开 Win32 原生管理窗口；无界面辅助程序只负责经过验证的
FAT16、FTL 与 ECC 读写，不启动浏览器，也不监听端口。

首次启动时，原生窗口会立即出现，NAND 数据在后台复制到：

```text
%LOCALAPPDATA%\Dream9288T\data
```

安装目录保持只读。关闭主窗口时，前端会先请求模拟器正常退出，使待写入的 NAND 数据落盘，
然后回收子进程。Windows 命名互斥量保证同一时间只有一个实例。

文件管理器打开前，前端会先请求模拟器正常退出并落盘；管理器关闭后再重新启动模拟器。
因此导入、导出、新建、改名和删除等操作不会与固件同时写 NAND。

启动顺序完全由原始固件控制：步步高启动画面、主菜单以及“日期、时间变化，请重新设置！”
提示均来自固件本身。发布版不传递 `--suppress-9288t-boot-dialogs`，也不保存、回放或跳转
日期弹窗前后的模拟器状态。

若只制作不含 NAND 的程序包：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\release\build_windows_release.ps1 -IncludeNand:$false
```
