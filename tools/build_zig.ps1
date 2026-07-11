param(
  [string]$Zig = ".tools\zig-0.16.0\zig.exe",
  [string]$OutDir = "build-zig",
  [switch]$SkipTests
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$zigPath = if ([IO.Path]::IsPathRooted($Zig)) { $Zig } else { Join-Path $repo $Zig }
$output = if ([IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path $repo $OutDir }
if (-not (Test-Path -LiteralPath $zigPath)) {
  throw "Zig compiler not found: $zigPath"
}
New-Item -ItemType Directory -Force -Path $output | Out-Null

$core = @(
  "src\c33\bus.cpp",
  "src\c33\cpu.cpp",
  "src\c33\disasm.cpp",
  "src\c33\vs1003.cpp"
)

Push-Location $repo
try {
  & $zigPath c++ -std=c++20 -O2 -Isrc @core `
    src\cli\elf_loader.cpp src\cli\main.cpp `
    -o (Join-Path $output "c33emu.exe")
  if ($LASTEXITCODE -ne 0) { throw "c33emu Zig build failed" }

  & $zigPath c++ -std=c++20 -O2 -Isrc @core tests\test_main.cpp `
    -o (Join-Path $output "c33emu_tests.exe")
  if ($LASTEXITCODE -ne 0) { throw "c33emu_tests Zig build failed" }

  if (-not $SkipTests) {
    & (Join-Path $output "c33emu_tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "c33emu tests failed" }
  }
} finally {
  Pop-Location
}

Write-Host "Zig build ready: $(Join-Path $output 'c33emu.exe')"
