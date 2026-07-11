param(
  [string]$InputNames = "docs\int_names.txt",
  [string]$OutIdc = "tools\nand\stage\apply_guessed_int_names.idc"
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

function Sanitize-IdaName([string]$Name) {
  $text = $Name.Trim()
  if ($text -eq "0" -or $text -eq "") {
    return ""
  }
  $text = $text -replace '[^A-Za-z0-9_]', '_'
  if ($text -match '^[0-9]') {
    $text = "int_$text"
  }
  return $text
}

$resolvedInput = Resolve-RepoPath $InputNames
$resolvedOutIdc = Resolve-RepoPath $OutIdc

if (-not (Test-Path -LiteralPath $resolvedInput)) {
  throw "interrupt name file not found: $resolvedInput"
}

$entries = @()
foreach ($line in Get-Content -LiteralPath $resolvedInput) {
  if ($line -notmatch 'RAM:([0-9A-Fa-f]{8})\s+.*\.long\s+(.+?)\s*$') {
    continue
  }

  $address = [Convert]::ToUInt32($Matches[1], 16)
  $rawName = $Matches[2].Trim()
  $name = Sanitize-IdaName $rawName
  if ($name -eq "") {
    continue
  }
  $vector = [uint32](($address - 0x02000000) / 4)
  $entries += [pscustomobject]@{
    Address = $address
    Vector = $vector
    Name = $name
    HandlerName = $name
  }
}

if ($entries.Count -eq 0) {
  throw "no interrupt-name entries parsed from $resolvedInput"
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedOutIdc) | Out-Null

$nameCounts = @{}
foreach ($entry in $entries) {
  if (-not $nameCounts.ContainsKey($entry.Name)) {
    $nameCounts[$entry.Name] = 0
  }
  $nameCounts[$entry.Name] += 1
}
foreach ($entry in $entries) {
  if ($nameCounts[$entry.Name] -gt 1) {
    $entry.HandlerName = "{0}_vec{1:000}" -f $entry.Name, $entry.Vector
  }
}

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('#include <idc.idc>')
$lines.Add('')
$lines.Add('static name_interrupt_vector(slot, slot_name, handler_name) {')
$lines.Add('  auto handler;')
$lines.Add('')
$lines.Add('  MakeNameEx(slot, sprintf("intvec_%03d_%s", (slot - 0x02000000) / 4, slot_name), SN_CHECK);')
$lines.Add('  handler = Dword(slot);')
$lines.Add('  if (handler != 0 && handler != BADADDR) {')
$lines.Add('    MakeNameEx(handler, handler_name, SN_CHECK);')
$lines.Add('    MakeCode(handler);')
$lines.Add('    AutoMark(handler, AU_CODE);')
$lines.Add('  }')
$lines.Add('}')
$lines.Add('')
$lines.Add('static main() {')
foreach ($entry in $entries) {
  $lines.Add(('  name_interrupt_vector(0x{0:x8}, "{1}", "{2}"); // vector {3}' -f $entry.Address, $entry.Name, $entry.HandlerName, $entry.Vector))
}
$lines.Add('  Message("Applied %d guessed BBK 9288T interrupt names from int_names.txt\n", ' + $entries.Count + ');')
$lines.Add('}')

Set-Content -LiteralPath $resolvedOutIdc -Value $lines -Encoding ASCII

Write-Host ("PASS interrupt IDC export: entries={0} idc={1}" -f $entries.Count, $resolvedOutIdc)
