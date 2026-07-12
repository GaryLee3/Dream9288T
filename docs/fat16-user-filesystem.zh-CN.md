# 9288T FAT16 用户文件系统

交互预览使用的可写 NAND 位于：

```text
tools\nand\stage_runtime\preview_runtime_nand.bin
```

模拟器会把固件执行的 NAND page program、copyback 和 block erase 增量写回这个文件。预览服务再次启动时会复用它，因此设置、播放列表和用户文件可以跨进程保存。只有显式设置 `DREAM9288T_RESET_RUNTIME_NAND=1` 才会从源镜像重新初始化并清空这些运行时改动。

## 导入和导出文件

### 网页文件管理（推荐）

启动交互预览后，点击页面右上角的 `Files`。文件管理面板会显示 FAT16 根目录和全部子目录，不隐藏 `系统`、`KERNEL.BIN` 或 `System Volume Information`。

面板支持：

- 点击目录进入、面包屑返回和刷新；
- 点击文件名或“下载”导出文件；
- 点击“上传文件”或把文件拖入列表上传；
- 新建目录、文件或目录改名；
- 文件和目录跨目录移动；
- 普通删除移入可见的“回收站”，并可按原路径还原或永久删除；
- 多文件一次事务上传和上传进度；
- 写入失败时自动恢复 NAND 事务备份；
- 查看已用、总量和剩余容量。

网页写操作会自动停止模拟器，让模拟器先把 NAND 改动落盘，再串行修改 FAT、FTL 标签和 ECC，最后重新启动模拟器并加载更新后的 NAND。用户不需要手工停止预览服务。

### 命令行管理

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

# 新建目录、改名和递归删除目录
python .\tools\nand\fat16_nand.py $nand mkdir "/资料"
python .\tools\nand\fat16_nand.py $nand rename /MP3/SONG.MP3 NEWNAME.MP3
python .\tools\nand\fat16_nand.py $nand remove "/资料" --recursive
```

`put` 支持 8.3 文件名和 FAT16 LFN 长文件名，也会同步两份 FAT。对于尚未映射的逻辑块，工具会分配全擦除的物理块，写入 Samsung FTL 标签，并重新生成每个修改页的 S1C33L05 ECC。

文件名和目录名会精确保留用户输入的大小写。FAT16 的 8.3 兼容短名仍按规范保持大写，例如 `file.txt` 同时具有短名 `FILE.TXT`，但 LFN 目录项会保存并向固件提供原始的 `file.txt`，避免应用按原路径引用时找不到文件。

导入或把文件改名为 `.mp3` 时，会先检查 ID3 边界以及至少两个完整、连续的 MPEG 音频帧。空文件、伪 MP3、越界 ID3 和截断帧会在修改 NAND、停止模拟器之前被拒绝，避免老固件的媒体扫描器读到畸形结构后卡死；有效 MP3 的码率、采样率和首帧位置会随写入结果返回。

主运行时 NAND 已放入 `MP3/SAMPLE.MP3`，可在真机固件的 `MP3 → 0 总列表` 中直接看到和播放。

当前 `SAMPLE.MP3` 是把本地测试资源 `tools/nand/stage/small1.mp3` 导入运行时 NAND 后改名得到的：文件内容为 16,300 字节，SHA-256 为 `89f1d1bf50f9d46ae85ffc957efe486462c58a85678d93e30cf2fbe132f4967c`。该文件没有 ID3 标签，仓库历史也没有记录它更早的外部来源，因此不能再可靠追溯到具体作者或下载地址。回归中的 16,319 次 SDI 写入包含固件额外送出的 19 字节结束/填充数据，不是 MP3 文件本身的长度。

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
- 小写目录和文件名能够以原始大小写重新列出，同时保留大写 8.3 短名兼容项。
- 有效 MP3 导入后 MP3 应用保持 `running`；畸形 MP3 返回 HTTP 400，模拟器 PID 与屏幕帧流不中断。
- 停止模拟器写入运行时 NAND、重新启动并复用该 NAND 后，固件总列表能看到新增文件。
- `SAMPLE.MP3` 的 VS1003 集成回归为 16,319 次 SDI 写入、16,319 次接受、0 次丢弃。
