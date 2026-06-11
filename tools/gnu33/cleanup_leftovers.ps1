param(
  [string]$Gnu33 = $env:GNU33
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrWhiteSpace($Gnu33)) {
  $candidates = @(
    "C:\EPSON\GNU33",
    "C:\Users\Gary\Desktop\epson\gnu33"
  )
  foreach ($candidate in $candidates) {
    if (Test-Path -LiteralPath $candidate) {
      $Gnu33 = $candidate
      break
    }
  }
}

if ([string]::IsNullOrWhiteSpace($Gnu33) -or -not (Test-Path -LiteralPath $Gnu33)) {
  throw "Set GNU33 to the Epson GNU33 directory."
}

$Gnu33 = (Resolve-Path -LiteralPath $Gnu33).Path
$names = @("as", "gdb", "ld", "objdump", "objcopy", "xgcc")
$targets = @(Get-Process -Name $names -ErrorAction SilentlyContinue |
  Where-Object { $_.Path -and $_.Path.StartsWith($Gnu33, [System.StringComparison]::OrdinalIgnoreCase) })

if ($targets.Count -eq 0) {
  Write-Host "No GNU33 leftover processes found under $Gnu33"
  exit 0
}

Write-Host "Stopping $($targets.Count) GNU33 process(es) under $Gnu33"
Stop-Process -Id ($targets | Select-Object -ExpandProperty Id) -Force -ErrorAction SilentlyContinue

$remaining = @(Get-Process -Name $names -ErrorAction SilentlyContinue |
  Where-Object { $_.Path -and $_.Path.StartsWith($Gnu33, [System.StringComparison]::OrdinalIgnoreCase) })
Write-Host "Remaining GNU33 process(es): $($remaining.Count)"
