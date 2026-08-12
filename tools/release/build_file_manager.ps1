param(
  [string]$Python = "python",
  [string]$OutputDirectory = "build-current\Release"
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$output = if ([IO.Path]::IsPathRooted($OutputDirectory)) {
  $OutputDirectory
} else {
  Join-Path $repo $OutputDirectory
}
$work = Join-Path $repo "build-current\pyinstaller-files"
$html = Join-Path $repo "tools\nand\screen_preview.html"
$server = Join-Path $repo "tools\nand\vram_preview_server.py"

& $Python -m PyInstaller --version | Out-Null
if ($LASTEXITCODE -ne 0) {
  throw "PyInstaller is required to build Dream9288T-Files.exe."
}

& $Python -m PyInstaller `
  --noconfirm --clean --onefile --windowed `
  --name Dream9288T-Files `
  --distpath $output `
  --workpath $work `
  --specpath $work `
  --paths (Join-Path $repo "tools\nand") `
  --add-data "$html;." `
  $server
if ($LASTEXITCODE -ne 0) {
  throw "Dream9288T-Files.exe build failed."
}

Write-Host "FAT16 file manager: $(Join-Path $output 'Dream9288T-Files.exe')"
