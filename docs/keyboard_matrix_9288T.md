# BBK 9288T keyboard matrix

This matrix is generated from the emulator's current `kDream9288TKeyCodes`
table in `src/cli/main.cpp`. Rows are selected by `key_scan_output_`; columns
are sampled as active-low bits. Use `--matrix-key ROW:COL` to press by matrix
position, or `--matrix-key-code CODE` to press by the firmware key code.

## Electrical matrix

| row | col0 | col1 | col2 | col3 | col4 | col5 | col6 | col7 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| R0 | `0x71` custom | `0x73` custom | `Space` `0x39` | NC `0x00` | `F5` `0x3f` | `J` `0x24` | `8` `0x09` | `F1` `0x3b` |
| R1 | `1` `0x02` | `Q` `0x10` | NC `0x00` | NC `0x00` | `0x6f` custom | `K` `0x25` | `9` `0x0a` | `0x74` custom |
| R2 | `2` `0x03` | `W` `0x11` | `A` `0x1e` | `0x70` custom | `0x78` custom | `L` `0x26` | `0` `0x0b` | `0x75` custom |
| R3 | `3` `0x04` | `E` `0x12` | `S` `0x1f` | `Z` `0x2c` | `F11` `0x57` | `0x68` custom | `F6` `0x40` | `0x76` custom |
| R4 | `4` `0x05` | `R` `0x13` | `D` `0x20` | `X` `0x2d` | `Esc` `0x01` | `N` `0x31` | `I` `0x17` | `0x79` custom |
| R5 | `5` `0x06` | `T` `0x14` | `F` `0x21` | `C` `0x2e` | `Enter` `0x1c` | `M` `0x32` | `O` `0x18` | NC `0x00` |
| R6 | `6` `0x07` | `Y` `0x15` | `G` `0x22` | `V` `0x2f` | `0x69` custom | `0x67` custom | `P` `0x19` | NC `0x00` |
| R7 | `7` `0x08` | `U` `0x16` | `H` `0x23` | `B` `0x30` | `0x6c` custom | `0x6d` custom | `0x72` custom | `0x6a` custom |

## Physical layout from photo

The photo shows this keyboard surface layout. The round top buttons are likely
GPIO or a separate scan group until verified.

| physical row | keys |
| --- | --- |
| Top buttons | 开始, 翻译, 朗文, 考场, 灯光, Power |
| K0 | MP3, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 发音 |
| K1 | 朗读, Q, W, E, R, T, Y, U, I, O, P, 音量 |
| K2 | 空格, A, S, D, F, G, H, J, K, L, blue up |
| K3 | Shift, 字体, Z, X, C, V, B, N, M, Up, blue down |
| K4 | 目录, 删除, 输入法, 帮助, 跳出, 输入, Left, Down, Right |

## Verification notes

- Press a matrix key directly:

```powershell
build\Release\c33emu.exe ... --matrix-key 5:4 --matrix-key-release-steps 50000
```

- Press by firmware key code:

```powershell
build\Release\c33emu.exe ... --matrix-key-code 0x1c --matrix-key-release-steps 50000
```

- The known PC-style codes map cleanly to numbers, letters, Space, Enter, and
  Esc. Custom codes `0x67` through `0x79`, plus `0x3b`, `0x3f`, `0x40`, and
  `0x57`, still need physical-label confirmation against the real firmware UI.
