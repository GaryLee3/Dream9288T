param(
  [string]$NativeApp = "",
  [string]$FileManager = "",
  [string]$Emulator = "",
  [string]$Nand = "",
  [string]$OutputDirectory = "release",
  [bool]$IncludeNand = $true
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$output = if ([IO.Path]::IsPathRooted($OutputDirectory)) { $OutputDirectory } else { Join-Path $repo $OutputDirectory }

$nativeCandidates = @(@(
  $NativeApp,
  (Join-Path $repo "build-current\Release\Dream9288T.exe")
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
if (-not $nativeCandidates) {
  throw "Dream9288T.exe not found; build the native Windows target first or pass -NativeApp."
}
$nativePath = (Resolve-Path -LiteralPath $nativeCandidates[0]).Path

$fileManagerCandidates = @(@(
  $FileManager,
  (Join-Path $repo "build-current\Release\Dream9288T-Files.exe")
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
if (-not $fileManagerCandidates) {
  throw "Dream9288T-Files.exe not found; build the FAT16 file manager helper first or pass -FileManager."
}
$fileManagerPath = (Resolve-Path -LiteralPath $fileManagerCandidates[0]).Path

$emulatorCandidates = @(@(
  $Emulator,
  (Join-Path $repo "build-current\Release\c33emu.exe"),
  (Join-Path $repo "build-zig\c33emu.exe")
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
if (-not $emulatorCandidates) {
  throw "c33emu.exe not found; build the emulator first or pass -Emulator."
}
$emulatorPath = (Resolve-Path -LiteralPath $emulatorCandidates[0]).Path

$bootstrapPath = Join-Path $repo "tools\nand\bootstrap_rom.bin"
if (-not (Test-Path -LiteralPath $bootstrapPath)) {
  throw "bootstrap_rom.bin not found."
}

$dist = Join-Path $output "Dream9288T"
New-Item -ItemType Directory -Force -Path $output | Out-Null
Remove-Item -LiteralPath $dist -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $dist | Out-Null

Copy-Item -LiteralPath $nativePath -Destination (Join-Path $dist "Dream9288T.exe") -Force
Copy-Item -LiteralPath $fileManagerPath -Destination (Join-Path $dist "Dream9288T-Files.exe") -Force
Copy-Item -LiteralPath $emulatorPath -Destination (Join-Path $dist "c33emu.exe") -Force
Copy-Item -LiteralPath $bootstrapPath -Destination (Join-Path $dist "bootstrap_rom.bin") -Force
New-Item -ItemType Directory -Force -Path (Join-Path $dist "data") | Out-Null

if ($IncludeNand) {
  $nandCandidates = @(@(
    $Nand,
    (Join-Path $repo "tools\nand\stage\9288t_no_music_try_zero50.bin")
  ) | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
  if (-not $nandCandidates) {
    throw "NAND image not found; pass -Nand or build with -IncludeNand:`$false."
  }
  Copy-Item -LiteralPath $nandCandidates[0] -Destination (Join-Path $dist "data\9288t_no_music_try_zero50.bin") -Force
}

$readme = @(
  'Double-click Dream9288T.exe to launch the native Windows application.',
  'The emulator and FAT16 file manager use native Windows windows; no browser or local HTTP page is required.',
  'Use File Manager to import, export, rename, create folders, or remove FAT16 entries.',
  'The emulator is paused before file management and resumes automatically afterward, preventing concurrent NAND writes.',
  'The first window appears immediately while the writable NAND is prepared in the background.',
  'Only one application instance can run at a time.',
  'Closing the window flushes NAND changes and stops the emulator.',
  'Writable data is stored under %LOCALAPPDATA%\Dream9288T; the installation folder remains read-only.',
  'The original firmware owns the complete boot flow, including its date/time warning and main menu.'
)
$readme | Set-Content -LiteralPath (Join-Path $dist "README.txt") -Encoding Ascii

$zip = Join-Path $output "Dream9288T-Windows.zip"
Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue
Compress-Archive -LiteralPath $dist -DestinationPath $zip -CompressionLevel Optimal
Write-Host "Native release folder: $dist"
Write-Host "Native release zip:    $zip"
