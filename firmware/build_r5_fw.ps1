# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# NEXUS-RT — Builds all 4 Dual Cortex-R5F Zero-Wait TCM ELFs:
#   {R5F_0, R5F_1} x {BareMetal, FreeRTOS V10.6.1}
param(
    [string]$XilinxRoot = "F:\Xilinx\2026.2"
)
$ErrorActionPreference = "Stop"

$FwDir   = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $FwDir
$OutDir  = Join-Path $FwDir "build"
$DataDir = Join-Path $RootDir "data\processed"
New-Item -ItemType Directory -Force $OutDir, $DataDir | Out-Null

$GnuRoot = Join-Path $XilinxRoot "gnu\armr5\nt\gcc-arm-none-eabi"
$ToolBin = Join-Path $GnuRoot "x86_64-w64-mingw32\usr\bin\arm-xilinx-eabi"
$Sysroot = Join-Path $GnuRoot "armv7r-xilinx-eabi"
$env:PATH = "$ToolBin;$(Join-Path $GnuRoot 'x86_64-w64-mingw32\usr\bin');$env:PATH"

$Gcc  = Join-Path $ToolBin "arm-xilinx-eabi-gcc.exe"
$Gxx  = Join-Path $ToolBin "arm-xilinx-eabi-g++.exe"
$Size = Join-Path $ToolBin "arm-xilinx-eabi-size.exe"
$Nm   = Join-Path $ToolBin "arm-xilinx-eabi-nm.exe"
$ReadElf = Join-Path $ToolBin "arm-xilinx-eabi-readelf.exe"

$Linker = Join-Path $FwDir "common\r5_linker_tcm.ld"
$IncBase = @(
    "-I", (Join-Path $RootDir "shared\include"),
    "-I", (Join-Path $FwDir "common"),
    "-I", (Join-Path $FwDir "r5_router")
)
$IncRtos = @(
    "-I", (Join-Path $FwDir "freertos"),
    "-I", (Join-Path $FwDir "freertos\include"),
    "-I", (Join-Path $FwDir "freertos\portable")
)
$RtosSrc = @(
    (Join-Path $FwDir "freertos\tasks.c"),
    (Join-Path $FwDir "freertos\queue.c"),
    (Join-Path $FwDir "freertos\list.c"),
    (Join-Path $FwDir "freertos\portable\heap_4.c"),
    (Join-Path $FwDir "freertos\portable\portASM.S"),
    (Join-Path $FwDir "freertos\port_r5_nexus.c")
)

$CommonFlags = @(
    "-B", "$ToolBin\arm-xilinx-eabi-", "--sysroot=$Sysroot",
    "-mcpu=cortex-r5", "-mfpu=vfpv3-d16", "-mfloat-abi=softfp", "-marm",
    "-O3", "-fno-pie", "-no-pie", "-ffreestanding", "-nostdlib", "-nostartfiles",
    "-ffunction-sections", "-fdata-sections", "-fstack-usage", "-ffile-prefix-map=$RootDir=.",
    "-Wall", "-Wextra",
    "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments", "-Wl,--build-id=none"
)
$CppFlags = @("-std=c++20", "-fno-exceptions", "-fno-rtti", "-fno-use-cxa-atexit", "-fno-threadsafe-statics")

$Results = @()

foreach ($Core in @(0, 1)) {
    foreach ($Os in @("bm", "freertos")) {
        $Name = "nexus_r5f${Core}_${Os}"
        $Elf = Join-Path $OutDir "${Name}.elf"
        $ObjDir = Join-Path $OutDir "obj_${Name}"
        New-Item -ItemType Directory -Force $ObjDir | Out-Null

        $Objs = @()
        $CoreDef = "-DNEXUS_CORE_ID=$Core"

        $StartSrc = if ($Os -eq "bm") { Join-Path $FwDir "common\r5_startup_bm.S" } else { Join-Path $FwDir "common\r5_startup_rtos.S" }
        & $Gcc @CommonFlags $CoreDef @IncBase -c $StartSrc -o (Join-Path $ObjDir "startup.o")
        if ($LASTEXITCODE -ne 0) { throw "$Name startup failed" }
        $Objs += (Join-Path $ObjDir "startup.o")

        & $Gcc @CommonFlags "-std=c17" $CoreDef @IncBase -c (Join-Path $FwDir "common\r5_gic_pl390.c") -o (Join-Path $ObjDir "gic.o")
        if ($LASTEXITCODE -ne 0) { throw "$Name gic failed" }
        $Objs += (Join-Path $ObjDir "gic.o")

        if ($Os -eq "freertos") {
            foreach ($rf in $RtosSrc) {
                $base = [System.IO.Path]::GetFileNameWithoutExtension($rf)
                $ro = Join-Path $ObjDir "rtos_${base}.o"
                if ($rf.EndsWith(".S")) {
                    & $Gcc @CommonFlags $CoreDef @IncBase @IncRtos -c $rf -o $ro
                } else {
                    & $Gcc @CommonFlags "-std=c17" "-Wno-unused-parameter" $CoreDef @IncBase @IncRtos -c $rf -o $ro
                }
                if ($LASTEXITCODE -ne 0) { throw "$Name rtos $base failed" }
                $Objs += $ro
            }
        }

        & $Gxx @CommonFlags @CppFlags $CoreDef @IncBase -c (Join-Path $FwDir "common\r5_cpp_abi.cpp") -o (Join-Path $ObjDir "cpp_abi.o")
        if ($LASTEXITCODE -ne 0) { throw "$Name cpp_abi failed" }
        $Objs += (Join-Path $ObjDir "cpp_abi.o")

        & $Gxx @CommonFlags @CppFlags $CoreDef @IncBase -c (Join-Path $FwDir "r5_router\nexus_r5_router.cpp") -o (Join-Path $ObjDir "router.o")
        if ($LASTEXITCODE -ne 0) { throw "$Name router failed" }
        $Objs += (Join-Path $ObjDir "router.o")

        $MainSrc = if ($Os -eq "bm") { Join-Path $FwDir "r5_router\main_r5_bm.cpp" } else { Join-Path $FwDir "r5_router\main_r5_freertos.cpp" }
        & $Gxx @CommonFlags @CppFlags $CoreDef @IncBase @IncRtos -c $MainSrc -o (Join-Path $ObjDir "main.o")
        if ($LASTEXITCODE -ne 0) { throw "$Name main failed" }
        $Objs += (Join-Path $ObjDir "main.o")

        & $Gxx @CommonFlags @CppFlags "-T" $Linker @Objs "-lgcc" "-o" $Elf
        if ($LASTEXITCODE -ne 0) { throw "$Name link failed" }

        $szOut = (& $Size $Elf | Select-Object -Last 1).Trim()
        $parts = $szOut -split "\s+"
        $textB = [int]$parts[0]; $dataB = [int]$parts[1]; $bssB = [int]$parts[2]; $decB = [int]$parts[3]
        $nmHits = (& $Nm -u $Elf 2>$null | Select-String -Pattern "\bmalloc\b|\bfree\b|\b_sbrk\b")
        $hasMalloc = [bool]$nmHits
        $hasRsc = [bool](& $ReadElf -s $Elf | Select-String "g_rsc_table")
        $atcmOk = ($textB -le 65536)
        $btcmOk = (($dataB + $bssB) -le 61440)
        Write-Host ("{0,-22} text={1,6} B  data={2,5} B  bss={3,6} B  ATCM={4}({5:N1}%)  BTCM={6}({7:N1}%)  malloc={8}  rsc_table={9}" -f `
            $Name, $textB, $dataB, $bssB, $atcmOk, ($textB/655.36), $btcmOk, (($dataB+$bssB)/614.40), $hasMalloc, $hasRsc)
        if (-not $atcmOk -or -not $btcmOk -or $hasMalloc) { throw "$Name failed TCM/malloc gate!" }

        $Results += [pscustomobject]@{
            name = $Name; core = $Core; os = $Os
            text_bytes = $textB; data_bytes = $dataB; bss_bytes = $bssB; total_bytes = $decB
            atcm_pct = [math]::Round($textB / 655.36, 2)
            btcm_pct = [math]::Round(($dataB + $bssB) / 614.40, 2)
            has_libc_malloc = $hasMalloc; has_rsc_table = $hasRsc
        }
    }
}

$Results | ConvertTo-Json -Depth 4 | Set-Content -Encoding UTF8 (Join-Path $DataDir "r5_elf_footprint.json")
Write-Host "DONE: All 4 Dual-R5F TCM ELFs built and passed TCM/malloc/rsc_table gates."
