# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# End-to-End Vivado 2026.2 Build + Bootgen Packaging (Scratch on F:\vivado_tmp_nexus_20261226)
param(
    [string]$XilinxRoot = "F:\Xilinx\2026.2",
    [switch]$SkipVivado
)
$ErrorActionPreference = "Stop"

# Sanitize malformed PATH entries containing newlines
$cleanPath = ($env:PATH -split ';' | Where-Object { $_ -and $_ -notmatch 'Microsoft Windows' -and $_ -notmatch "`n" }) -join ';'
$env:PATH = $cleanPath

$HwDir   = Split-Path -Parent $MyInvocation.MyCommand.Path
$Vivado  = Join-Path $XilinxRoot "Vivado\bin\vivado.bat"
$TclFile = Join-Path $HwDir "vivado\build_nexus_pl.tcl"
$PkgPs1  = Join-Path $HwDir "package\build_pkg.ps1"
$LogDir  = "F:\vivado_tmp_nexus_20261226"

New-Item -ItemType Directory -Force $LogDir | Out-Null

if (-not $SkipVivado) {
    if (-not (Test-Path $Vivado)) { throw "vivado.bat not found: $Vivado" }
    Write-Host "=== Running Vivado 2026.2 batch build (200 MHz NEXUS-RT PL on F:\) ==="
    Push-Location $LogDir
    try {
        & $Vivado -mode batch -source $TclFile -log (Join-Path $LogDir "vivado_nexus.log") -journal (Join-Path $LogDir "vivado_nexus.jou")
        if ($LASTEXITCODE -ne 0) { throw "Vivado build failed with exit code $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
}

Write-Host "=== Packaging nexus-rt-arch.bit.bin ==="
& $PkgPs1 -XilinxRoot $XilinxRoot
if ($LASTEXITCODE -ne 0) { throw "Packaging failed with exit code $LASTEXITCODE" }

Write-Host "DONE: NEXUS-RT 200 MHz PL bitstream & .bit.bin ready."
