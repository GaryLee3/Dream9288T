#!/usr/bin/env bash
set -euo pipefail

repo="$(cd "$(dirname "$0")/../.." && pwd)"
if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "macOS packages must be built on macOS so PyInstaller can use the matching Apple runtime." >&2
  exit 2
fi

nand="${1:-$repo/tools/nand/stage/9288t_no_music_try_zero50.bin}"
output="${2:-$repo/release}"
if [[ ! -f "$nand" ]]; then
  echo "NAND image not found: $nand" >&2
  exit 2
fi

build="$repo/build-macos"
venv="$build/package-venv"
rm -rf "$build/package" "$build/pyinstaller" "$output/Dream9288T.app"
mkdir -p "$build" "$output"

cmake -S "$repo" -B "$build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --config Release --target c33emu --parallel

python3 -m venv "$venv"
"$venv/bin/python" -m pip install --disable-pip-version-check \
  "pyinstaller==6.21.0" "pywebview==6.2.1"

emulator="$build/c33emu"
if [[ ! -x "$emulator" && -x "$build/Release/c33emu" ]]; then
  emulator="$build/Release/c33emu"
fi
if [[ ! -x "$emulator" ]]; then
  echo "c33emu was not produced by the macOS build." >&2
  exit 2
fi

"$venv/bin/python" -m PyInstaller \
  --noconfirm --clean --windowed --onedir \
  --name Dream9288T \
  --osx-bundle-identifier com.garylee.dream9288t \
  --distpath "$build/package" \
  --workpath "$build/pyinstaller" \
  --specpath "$build/pyinstaller" \
  --paths "$repo/tools/nand" \
  --hidden-import webview \
  --hidden-import webview.platforms.cocoa \
  --add-binary "$emulator:." \
  --add-data "$repo/tools/nand/screen_preview.html:." \
  --add-data "$repo/tools/nand/bootstrap_rom.bin:." \
  --add-data "$nand:data/9288t_no_music_try_zero50.bin" \
  "$repo/tools/nand/vram_preview_server.py"

app="$build/package/Dream9288T.app"
if [[ ! -d "$app" ]]; then
  echo "PyInstaller did not create Dream9288T.app." >&2
  exit 2
fi

cp -R "$app" "$output/Dream9288T.app"
archive="$output/Dream9288T-macOS-$(uname -m).zip"
rm -f "$archive"
ditto -c -k --sequesterRsrc --keepParent "$output/Dream9288T.app" "$archive"
echo "macOS app: $output/Dream9288T.app"
echo "macOS zip: $archive"
