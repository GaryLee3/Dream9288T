param(
  [int]$Port = 8766,
  [string]$Emulator = "build-zig\c33emu.exe",
  [string]$StageDir = "tools\nand\stage_runtime",
  [switch]$ResetRuntimeNand
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$emulatorPath = if ([IO.Path]::IsPathRooted($Emulator)) { $Emulator } else { Join-Path $repo $Emulator }
$stagePath = if ([IO.Path]::IsPathRooted($StageDir)) { $StageDir } else { Join-Path $repo $StageDir }
if (-not (Test-Path -LiteralPath $emulatorPath)) {
  throw "Emulator not found: $emulatorPath"
}

$env:DREAM9288T_EMULATOR = (Resolve-Path -LiteralPath $emulatorPath).Path
$env:DREAM9288T_PREVIEW_STAGE_DIR = [IO.Path]::GetFullPath($stagePath)
$env:DREAM9288T_PREVIEW_PORT = [string]$Port
$env:DREAM9288T_BROWSER_VS1003_AUDIO = "1"
$env:DREAM9288T_RESET_RUNTIME_NAND = if ($ResetRuntimeNand) { "1" } else { "0" }

Push-Location $repo
try {
  python .\tools\nand\vram_preview_server.py --mode interactive --port $Port
} finally {
  Pop-Location
}
