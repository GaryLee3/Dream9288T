param(
  [string]$Python = "python",
  [string]$Emulator = "",
  [string]$Nand = "",
  [string]$OutputDirectory = "release",
  [bool]$IncludeNand = $true
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$output = if ([IO.Path]::IsPathRooted($OutputDirectory)) { $OutputDirectory } else { Join-Path $repo $OutputDirectory }
$emulatorCandidates = @(
  $Emulator,
  (Join-Path $repo "build-current\Release\c33emu.exe"),
  (Join-Path $repo "build-zig\c33emu.exe")
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) }
if (-not $emulatorCandidates) {
  throw "c33emu.exe not found; build the emulator first or pass -Emulator."
}
$emulatorPath = (Resolve-Path -LiteralPath $emulatorCandidates[0]).Path

$savedErrorActionPreference = $ErrorActionPreference
$ErrorActionPreference = "Continue"
& $Python -c "import PyInstaller" 2>$null
$pyInstallerMissing = $LASTEXITCODE -ne 0
$ErrorActionPreference = $savedErrorActionPreference
if ($pyInstallerMissing) {
  & $Python -m pip install --disable-pip-version-check pyinstaller
  if ($LASTEXITCODE -ne 0) { throw "PyInstaller installation failed." }
}

$work = Join-Path $output "work"
$dist = Join-Path $output "Dream9288T"
$pyInstallerDist = Join-Path $output "Dream9288TApp"
$spec = Join-Path $output "spec"
New-Item -ItemType Directory -Force -Path $output | Out-Null
Remove-Item -LiteralPath $work,$dist,$pyInstallerDist,$spec -Recurse -Force -ErrorAction SilentlyContinue

& $Python -m PyInstaller --noconfirm --clean --windowed --onedir `
  --name Dream9288TApp `
  --distpath $output --workpath $work --specpath $spec `
  --paths (Join-Path $repo "tools\nand") `
  --add-data "$(Join-Path $repo 'tools\nand\screen_preview.html');." `
  --add-data "$(Join-Path $repo 'tools\nand\bootstrap_rom.bin');." `
  (Join-Path $repo "tools\nand\vram_preview_server.py")
if ($LASTEXITCODE -ne 0) { throw "Preview executable build failed." }
Move-Item -LiteralPath $pyInstallerDist -Destination $dist
Move-Item -LiteralPath (Join-Path $dist "Dream9288TApp.exe") -Destination (Join-Path $dist "Dream9288T.exe")

Copy-Item -LiteralPath $emulatorPath -Destination (Join-Path $dist "c33emu.exe") -Force
New-Item -ItemType Directory -Force -Path (Join-Path $dist "data") | Out-Null

if ($IncludeNand) {
  $nandCandidates = @(
    $Nand,
    (Join-Path $repo "tools\nand\stage_runtime\preview_runtime_nand.bin"),
    (Join-Path $repo "tools\nand\stage\9288t_no_music_try_zero50.bin")
  ) | Where-Object { $_ -and (Test-Path -LiteralPath $_) }
  if (-not $nandCandidates) {
    throw "NAND image not found; pass -Nand or build with -IncludeNand:`$false."
  }
  Copy-Item -LiteralPath $nandCandidates[0] -Destination (Join-Path $dist "data\9288t_no_music_try_zero50.bin") -Force
}

$readme = @(
  'Double-click Dream9288T.exe to launch the standalone App window.',
  'Only one App instance can run at a time. Closing the App flushes FAT16/NAND changes and stops the emulator.',
  'Writable data is stored under %LOCALAPPDATA%\Dream9288T; the installation folder remains read-only.',
  'The x64 basic-block JIT and native 2bpp frame transport are enabled by default.',
  'Python, CMake, a compiler, and a separate browser tab are not required.'
)
$readme | Set-Content -LiteralPath (Join-Path $dist "README.txt") -Encoding Ascii

$zip = Join-Path $output "Dream9288T-Windows.zip"
Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue
Compress-Archive -LiteralPath $dist -DestinationPath $zip -CompressionLevel Optimal
Write-Host "Release folder: $dist"
Write-Host "Release zip:    $zip"
