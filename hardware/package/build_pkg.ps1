# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Packages nexus_rt_arch.bit -> nexus-rt-arch.bit.bin via Xilinx Bootgen
param(
    [string]$XilinxRoot = "F:\Xilinx\2026.2"
)
$ErrorActionPreference = "Stop"

# Sanitize malformed PATH entries containing newlines
$cleanPath = ($env:PATH -split ';' | Where-Object { $_ -and $_ -notmatch 'Microsoft Windows' -and $_ -notmatch "`n" }) -join ';'
$env:PATH = $cleanPath

$PkgDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$Bootgen = Join-Path $XilinxRoot "Vivado\bin\bootgen.bat"
if (-not (Test-Path $Bootgen)) { throw "bootgen.bat not found: $Bootgen" }

Push-Location $PkgDir
try {
    & $Bootgen -arch zynqmp -image "nexus_bit.bif" -process_bitstream bin -w
    if ($LASTEXITCODE -ne 0) { throw "bootgen failed ($LASTEXITCODE)" }
    Move-Item -Force "nexus_rt_arch.bit.bin" "nexus-rt-arch.bit.bin"
} finally {
    Pop-Location
}
$sz = (Get-Item (Join-Path $PkgDir "nexus-rt-arch.bit.bin")).Length
Write-Host "PACKAGED: $(Join-Path $PkgDir 'nexus-rt-arch.bit.bin') ($sz bytes)"
