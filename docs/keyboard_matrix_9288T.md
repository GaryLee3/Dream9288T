# BBK 9288T keyboard matrix

This matrix is generated from the emulator's current `kDream9288TKeyCodes`
table in `src/cli/main.cpp`. Rows are selected by `key_scan_output_`; columns
are sampled as active-low bits. Use `--matrix-key ROW:COL` to press by matrix
position, or `--matrix-key-code CODE` to press by the firmware key code.

## Electrical matrix

| row | col0 | col1 | col2 | col3 | col4 | col5 | col6 | col7 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| R0 | MP3 `0x71` | Brightness `0x73` | `Space` `0x39` | NC `0x00` | `F5` `0x3f` | `J` `0x24` | `8` `0x09` | `F1` `0x3b` |
| R1 | `1` `0x02` | `Q` `0x10` | NC `0x00` | NC `0x00` | `0x6f` custom | `K` `0x25` | `9` `0x0a` | Translate `0x74` |
| R2 | `2` `0x03` | `W` `0x11` | `A` `0x1e` | `0x78` custom | IME `0x70` | `L` `0x26` | `0` `0x0b` | Longman `0x75` |
| R3 | `3` `0x04` | `E` `0x12` | `S` `0x1f` | `Z` `0x2c` | Help `0x57` | PageUp `0x68` | `F6` `0x40` | Exam `0x76` |
| R4 | `4` `0x05` | `R` `0x13` | `D` `0x20` | `X` `0x2d` | `Esc` `0x01` | `N` `0x31` | `I` `0x17` | `0x79` custom |
| R5 | `5` `0x06` | `T` `0x14` | `F` `0x21` | `C` `0x2e` | Enter `0x1c` | `M` `0x32` | `O` `0x18` | NC `0x00` |
| R6 | `6` `0x07` | `Y` `0x15` | `G` `0x22` | `V` `0x2f` | `0x69` custom | Up `0x72` | `P` `0x19` | NC `0x00` |
| R7 | `7` `0x08` | `U` `0x16` | `H` `0x23` | `B` `0x30` | Down `0x6c` | PageDown `0x6d` | Volume `0x67` | `0x6a` custom |

## Physical layout from photo

The photo shows this keyboard surface layout. The web preview should keep these
keycap labels unchanged. Only the `row:col` sent by each key should be updated
as firmware testing confirms the encoding.

| physical row | keys |
| --- | --- |
| Top buttons | 开始, 翻译, 朗文, 考场, 灯光, Power |
| K0 | MP3, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 发音 |
| K1 | 明暗, Q, W, E, R, T, Y, U, I, O, P, 音量 |
| K2 | 空格, A, S, D, F, G, H, J, K, L, blue up |
| K3 | Shift, 字体, Z, X, C, V, B, N, M, Up, blue down |
| K4 | 目录, 删除, 输入法, 帮助, 跳出, 输入, Left, Down, Right |

## Verification notes

- Press a matrix key directly:

```powershell
build\Release\c33emu.exe ... --matrix-key 7:4 --matrix-key-release-steps 50000
```

- Press by firmware key code:

```powershell
build\Release\c33emu.exe ... --matrix-key-code 0x1c --matrix-key-release-steps 50000
```

- The known PC-style codes map cleanly to numbers, letters, Space, Enter, and
  Esc. Confirmed extra keys: `R0:C0` MP3, `R0:C1` Brightness,
  `R7:C6` Volume, `R1:C7` Translate, `R3:C7` Exam, `R2:C4` IME,
  `R0:C7` Start, `R0:C4` Catalog, `R4:C4` Escape/Jump, `R2:C3` Font,
  `R6:C4` Left, `R6:C5` Up, `R7:C4` Down, `R7:C7` Right,
  `R5:C4` Enter, `R3:C5` PageUp, `R7:C5` PageDown.
  The top `灯光` key encoding is still unknown.
  Custom codes `0x67` through `0x79`, plus `0x3b`, `0x3f`, `0x40`, and
  `0x57`, still need physical-label confirmation against the real firmware UI.
- 9288T is a full-keyboard model. P06 is matrix column 6 for `8`, `9`, `0`,
  `I`, `O`, and `P`; it must not be forced high by pen/touch-up emulation.
- Shift is not on the matrix and is not P07 on 9288T. Firmware function
  `0x02135bac` reads `KEY6` bit 4 (`0x000402c4`, low-active) and is called by
  GUI/text selection paths as the Shift-state function. The DT2 reference
  driver's old P07 note does not apply here: P07 overlaps the matrix C7 sample
  path in this emulator and pulling it low falsely affects `Rx:C7` keys.
- `KEY6` bit 3 is exposed as `K6.3` in the preview page for testing, but it is
  not the Shift path; firmware function `0x02135b94` has only a small number of
  call sites.

## Unconfirmed matrix positions to test

These row/column positions are either unused in the photo mapping or still only
known by firmware code. In `vram_preview.html`, use the raw matrix test buttons
whose labels are exactly `R#:C#`. For example, clicking `R2:C4` sends
`row=2,column=4`; if it opens IME, then the physical `输入法` key should be wired
to `data-key="2:4"`.

| row:col | code | current guess |
| --- | --- | --- |
| R0:C3 | `0x00` | NC / maybe unused |
| R1:C2 | `0x00` | NC / maybe unused |
| R1:C3 | `0x00` | NC / maybe unused |
| R1:C4 | `0x6f` | Delete / unverified |
| R3:C6 | `0x40` | Speech / unverified |
| R4:C7 | `0x79` | Power / unverified |
| R5:C7 | `0x00` | NC / maybe unused |
| R6:C7 | `0x00` | NC / maybe unused |
