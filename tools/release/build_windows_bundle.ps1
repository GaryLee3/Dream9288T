param(
  [string]$Python = "python",
  [string]$Nand = "",
  [string]$OutputDirectory = "release"
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$cmakeCandidates = @(@(
  (Get-Command cmake -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1),
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
if (-not $cmakeCandidates) {
  throw "CMake was not found."
}
$cmake = $cmakeCandidates[0]

& $cmake --build (Join-Path $repo "build-current") --config Release --target Dream9288T c33emu --parallel
if ($LASTEXITCODE -ne 0) {
  throw "Native Windows build failed."
}

& (Join-Path $PSScriptRoot "build_file_manager.ps1") -Python $Python

$arguments = @{
  NativeApp = Join-Path $repo "build-current\Release\Dream9288T.exe"
  FileManager = Join-Path $repo "build-current\Release\Dream9288T-Files.exe"
  Emulator = Join-Path $repo "build-current\Release\c33emu.exe"
  OutputDirectory = $OutputDirectory
  IncludeNand = $true
}
if ($Nand) {
  $arguments.Nand = $Nand
}
& (Join-Path $PSScriptRoot "build_windows_release.ps1") @arguments
