# 9288T FAT16 用户文件系统

交互预览使用的可写 NAND 位于：

```text
tools\nand\stage_runtime\preview_runtime_nand.bin
```

模拟器会把固件执行的 NAND page program、copyback 和 block erase 增量写回这个文件。预览服务再次启动时会复用它，因此设置、播放列表和用户文件可以跨进程保存。只有显式设置 `DREAM9288T_RESET_RUNTIME_NAND=1` 才会从源镜像重新初始化并清空这些运行时改动。

## 导入和导出文件

修改 NAND 前必须先停止预览服务，避免模拟器和管理工具同时写同一个镜像。

```powershell
$nand = ".\tools\nand\stage_runtime\preview_runtime_nand.bin"

# 查看容量和 FTL 映射
python .\tools\nand\fat16_nand.py $nand info

# 查看 MP3 目录
python .\tools\nand\fat16_nand.py $nand list /MP3

# 导入文件；省略目标路径时默认写入 /MP3/<源文件名>
python .\tools\nand\fat16_nand.py $nand put C:\Music\SONG.MP3 /MP3/SONG.MP3

# 导出和删除
python .\tools\nand\fat16_nand.py $nand extract /MP3/SONG.MP3 C:\Temp\SONG.MP3
python .\tools\nand\fat16_nand.py $nand remove /MP3/SONG.MP3
```

`put` 支持 8.3 文件名和 FAT16 LFN 长文件名，也会同步两份 FAT。对于尚未映射的逻辑块，工具会分配全擦除的物理块，写入 Samsung FTL 标签，并重新生成每个修改页的 S1C33L05 ECC。

主运行时 NAND 已放入 `MP3/SAMPLE.MP3`，可在真机固件的 `MP3 → 0 总列表` 中直接看到和播放。

## 启动交互预览

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\start_preview.ps1
```

页面地址：

```text
http://127.0.0.1:8766/screen_preview.html?browserAudio=1
```

默认启动不会覆盖运行时 NAND。确实需要恢复源镜像时才使用：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\start_preview.ps1 -ResetRuntimeNand
```

## 已验证链路

- FAT16 boot sector 位于逻辑偏移 `0x4000`，扇区 512 字节，每簇 32 扇区。
- 独立扫描器能重新发现管理工具写入的 FTL block、目录项和文件内容。
- 文件写入、提取、SHA-256 校验、删除、LFN 重建均已通过回归。
- 停止模拟器写入运行时 NAND、重新启动并复用该 NAND 后，固件总列表能看到新增文件。
- `SAMPLE.MP3` 的 VS1003 集成回归为 16,319 次 SDI 写入、16,319 次接受、0 次丢弃。
