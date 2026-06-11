param(
  [string]$Dump = "D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin",
  [int]$Pages = 0,
  [int]$MaxMismatches = 32,
  [string]$OutJson = "tools\nand\stage\samsung_1bit_ecc.json"
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.IO;

public sealed class NandEccMismatch {
  public int Page { get; set; }
  public int Chunk { get; set; }
  public int Area { get; set; }
  public int SpareOffset { get; set; }
  public string Expected { get; set; }
  public string Stored { get; set; }
}

public sealed class NandEccVerifyResult {
  public string Dump { get; set; }
  public long FileBytes { get; set; }
  public int TotalPages { get; set; }
  public int PagesChecked { get; set; }
  public int EccAreasChecked { get; set; }
  public int MismatchCount { get; set; }
  public List<NandEccMismatch> Mismatches { get; set; }

  public NandEccVerifyResult() {
    Mismatches = new List<NandEccMismatch>();
  }
}

public static class NandEccVerifier {
  private const int PageData = 2048;
  private const int PageSpare = 64;
  private const int PageStride = PageData + PageSpare;

  public static NandEccVerifyResult Verify(string path, int requestedPages, int maxMismatches) {
    byte[] data = File.ReadAllBytes(path);
    int totalPages = data.Length / PageStride;
    int pagesToCheck = requestedPages <= 0 ? totalPages : Math.Min(requestedPages, totalPages);
    var result = new NandEccVerifyResult {
      Dump = path,
      FileBytes = data.LongLength,
      TotalPages = totalPages,
      PagesChecked = pagesToCheck,
      EccAreasChecked = pagesToCheck * 8
    };

    for (int page = 0; page < pagesToCheck; page++) {
      int pageBase = page * PageStride;
      int spareBase = pageBase + PageData;
      for (int chunk = 0; chunk < 4; chunk++) {
        int chunkBase = pageBase + chunk * 512;
        byte[] area0 = ComputeArea(data, chunkBase);
        byte[] area1 = ComputeArea(data, chunkBase + 256);

        // Samsung large-page OOB order in this dump is LP low, LP high, CP.
        CompareArea(result, data, page, chunk, 1, spareBase + chunk * 16 + 8, area1, maxMismatches);
        CompareArea(result, data, page, chunk, 0, spareBase + chunk * 16 + 13, area0, maxMismatches);
      }
    }

    return result;
  }

  private static void CompareArea(NandEccVerifyResult result, byte[] data, int page, int chunk, int area, int spareOffset, byte[] ecc, int maxMismatches) {
    byte[] expected = new byte[] { ecc[1], ecc[2], ecc[0] };
    bool mismatch = data[spareOffset] != expected[0] || data[spareOffset + 1] != expected[1] || data[spareOffset + 2] != expected[2];
    if (!mismatch) {
      return;
    }

    result.MismatchCount += 1;
    if (result.Mismatches.Count < maxMismatches) {
      result.Mismatches.Add(new NandEccMismatch {
        Page = page,
        Chunk = chunk,
        Area = area,
        SpareOffset = spareOffset - (page * PageStride + PageData),
        Expected = Hex3(expected[0], expected[1], expected[2]),
        Stored = Hex3(data[spareOffset], data[spareOffset + 1], data[spareOffset + 2])
      });
    }
  }

  private static byte[] ComputeArea(byte[] data, int offset) {
    int cp = 0x3f;
    int lp = 0xffff;
    int count = 0;
    for (int i = 0; i < 256; i++) {
      int value = data[offset + i];
      int d0 = (value >> 0) & 1;
      int d1 = (value >> 1) & 1;
      int d2 = (value >> 2) & 1;
      int d3 = (value >> 3) & 1;
      int d4 = (value >> 4) & 1;
      int d5 = (value >> 5) & 1;
      int d6 = (value >> 6) & 1;
      int d7 = (value >> 7) & 1;
      int cpDelta =
        ((d0 ^ d2 ^ d4 ^ d6) << 0) |
        ((d1 ^ d3 ^ d5 ^ d7) << 1) |
        ((d0 ^ d1 ^ d4 ^ d5) << 2) |
        ((d2 ^ d3 ^ d6 ^ d7) << 3) |
        ((d0 ^ d1 ^ d2 ^ d3) << 4) |
        ((d4 ^ d5 ^ d6 ^ d7) << 5);
      cp = (cp ^ cpDelta) & 0x3f;

      int dall = d0 ^ d1 ^ d2 ^ d3 ^ d4 ^ d5 ^ d6 ^ d7;
      if (dall != 0) {
        for (int bitIndex = 0; bitIndex < 8; bitIndex++) {
          int countBit = (count >> bitIndex) & 1;
          if (countBit == 0) {
            lp ^= 1 << (bitIndex * 2);
          } else {
            lp ^= 1 << (bitIndex * 2 + 1);
          }
        }
        lp &= 0xffff;
      }
      count += 1;
    }

    return new byte[] {
      (byte)(0x03 | ((cp & 0x3f) << 2)),
      (byte)(lp & 0xff),
      (byte)((lp >> 8) & 0xff)
    };
  }

  private static string Hex3(byte a, byte b, byte c) {
    return String.Format("{0:x2} {1:x2} {2:x2}", a, b, c);
  }
}
"@

$resolvedDump = Resolve-RepoPath $Dump
if (-not (Test-Path -LiteralPath $resolvedDump)) {
  throw "NAND dump not found: $resolvedDump"
}

$result = [NandEccVerifier]::Verify($resolvedDump, $Pages, $MaxMismatches)
$json = $result | ConvertTo-Json -Depth 6

if (-not [string]::IsNullOrWhiteSpace($OutJson)) {
  $resolvedOut = Resolve-RepoPath $OutJson
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedOut) | Out-Null
  Set-Content -LiteralPath $resolvedOut -Value $json -Encoding ASCII
}

Write-Output $json
