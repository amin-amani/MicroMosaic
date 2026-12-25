# MM-020-B: simple PowerShell wrapper for scripts/pcb_real_benchmark.py.
# Windows PowerShell 5.1 or newer. Exit codes: 0 = finished, non-zero = failed.
#
# Example (paths with spaces must stay inside quotes):
#   .\scripts\pcb_real_benchmark.ps1 -Root "C:\data\pc b\fixtures" -Map "C:\data\pc b\fixtures\map\map.jpg" `
#       -Reference "C:\data\pcb-layout-reference-v1.private.json" -Out "C:\results\mm020b" `
#       -Archive "C:\downloads\pcb-fixtures-v1.rar" -Diag "C:\work\pcb-diag\Release\pcb-localize-diag.exe"
param(
  [Parameter(Mandatory = $true)][string]$Root,       # extracted fixture root (contains map\ and macro-sample1\, macro-sample2\)
  [Parameter(Mandatory = $true)][string]$Map,        # path to map\map.jpg
  [Parameter(Mandatory = $true)][string]$Reference,  # path to pcb-layout-reference-v1.private.json
  [Parameter(Mandatory = $true)][string]$Out,        # NEW output directory (outside the fixture root)
  [string]$Archive,                                  # optional: fixture archive for sources.json verification
  [string]$Diag,                                     # optional: prebuilt pcb-localize-diag.exe
  [string]$OpenCVDir,                                # optional: OpenCV CMake config dir used when -Diag is absent
  [string]$Python = "python",                        # python launcher on PATH
  [string]$Seeds = "1,2",                            # replicate seeds passed through to the runner
  [double]$Timeout = 1800                            # seconds allowed per diagnostic process
)

$ErrorActionPreference = "Stop"
$runner = Join-Path $PSScriptRoot "pcb_real_benchmark.py"
if (-not (Test-Path -LiteralPath $runner)) {
  Write-Error "runner not found: $runner"
  exit 2
}
$argumentList = @($runner,
  "--root", $Root, "--map", $Map, "--reference", $Reference, "--out", $Out,
  "--seeds", $Seeds, "--timeout", ("{0}" -f $Timeout))
if ($Archive)   { $argumentList += @("--archive", $Archive) }
if ($Diag)      { $argumentList += @("--diag", $Diag) }
if ($OpenCVDir) { $argumentList += @("--opencv-dir", $OpenCVDir) }

& $Python @argumentList
if ($LASTEXITCODE -ne 0) {
  Write-Error "benchmark failed with exit code $LASTEXITCODE"
  exit $LASTEXITCODE
}
Write-Host "benchmark finished; results in $Out and $Out.zip"
exit 0
