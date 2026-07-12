# Dream9288T Windows App 打包

执行：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\release\build_windows_release.ps1
```

脚本会生成：

- `release\Dream9288T\Dream9288T.exe`：无控制台的 Windows App 启动程序；
- `release\Dream9288T\c33emu.exe`：S1C33 模拟器核心；
- `release\Dream9288T\data`：只读发布资源和初始 NAND；
- `release\Dream9288T-Windows.zip`：可分发压缩包。

用户双击 `Dream9288T.exe` 后，程序会启动本地模拟服务，并通过 Microsoft Edge 的独立 App
窗口显示界面，不会打开普通浏览器标签页。关闭 App 窗口时，模拟器会先保存待写入的 FAT16/NAND
数据，再结束后台进程。

运行时可写数据位于：

```text
%LOCALAPPDATA%\Dream9288T\data
```

Edge App 的独立配置位于：

```text
%LOCALAPPDATA%\Dream9288T\WebViewProfile
```

安装目录保持只读，因此可以放在 `Program Files`。程序使用 Windows 命名互斥量限制为单实例，
HTTP 端口由系统自动分配；模拟器子进程使用“高于正常”优先级，显示窗口启用 GPU rasterization
和 zero-copy 参数。

Windows x64 App 默认启用热点基本块 JIT：算术、比较、条件跳转和常用内存读取会编译为受保护的
原生机器码，代码页发生写入时会自动失效。未支持指令、动态未对齐访问、固件兼容钩子和外设边界
会安全回到解释器。临时排查兼容性时，可在启动前设置 `DREAM9288T_JIT=0` 关闭 JIT。

屏幕帧在模拟器、服务端和网页之间使用原生 2bpp 灰阶传输；240×160 每帧为 9600 字节，网页端
只在最终绘制时展开为 RGBA，避免传输 115200 字节的 RGB24 帧。

若只制作不含 NAND 的程序包：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\release\build_windows_release.ps1 -IncludeNand:$false
```

开发调试时仍可启动普通网页模式：

```powershell
python .\tools\nand\vram_preview_server.py --mode interactive --port 8766
```

打包后的程序也支持 `--no-app-window`，用于自动化测试而不创建可见窗口。
