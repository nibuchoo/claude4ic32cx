# Builds the bootloader (0x01000000, 32 KB) with the device default startup
# code and linker script. Output: build\<device>\bootloader.elf / .hex / .map
# Core0 must then be linked with -DBOOTLOADER_PRESENT (no boot stub).
# MTC uses PIC32CX2051MTC128, MTSH uses PIC32CX2051MTSH128: the device
# selects the flash layout in src/fw_update_if.h.
param (
    [ValidateSet("MTSH", "MTC")]
    [string]$Device  = "MTSH",
    [string]$Xc32Bin = "C:\Program Files\Microchip\xc32\v5.00\bin",
    [string]$DfpRoot = "C:/Program Files/Microchip/MPLABX/v6.30/packs/Microchip/PIC32CX-MT_DFP/1.4.152"
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
$out = "build/$($Device.ToLower())"
New-Item -ItemType Directory -Force $out | Out-Null

$processor = @{ "MTSH" = "32CX2051MTSH128"; "MTC" = "32CX2051MTC128" }[$Device]

$cc = Join-Path $Xc32Bin "xc32-gcc.exe"
$bin2hex = Join-Path $Xc32Bin "xc32-bin2hex.exe"
# Core0's Harmony plib for SEFC0/SEFC1/DWDT init: same flash and watchdog setup as the app
$cfg = "../src/config/pic32cx$($Device.ToLower())_db"
$sources = @("bl_main.c", "bl_install.c", "../src/fwu_sha256.c",
             "$cfg/peripheral/sefc/plib_sefc0.c", "$cfg/peripheral/sefc/plib_sefc1.c", "$cfg/peripheral/dwdt/plib_dwdt.c")

& $cc "-mprocessor=$processor" "-mdfp=$DfpRoot/PIC32CX-$Device" `
    -O1 -g -Wall -Wextra -ffunction-sections -fdata-sections -fno-common `
    -I. -I../src -I"$cfg" -I"$cfg/peripheral/sefc" -I"$cfg/peripheral/dwdt" `
    "-Wl,--gc-sections,-Map=$out/bootloader.map,--memorysummary,$out/memoryfile.xml,-DROM_ORIGIN=0x1000000,-DROM_LENGTH=0x8000" `
    -o "$out/bootloader.elf" @sources
if ($LASTEXITCODE -ne 0) { throw "bootloader build failed" }

# bin2hex (as MPLAB uses) writes only what is programmed: no RAM copies of .ramfunc
& $bin2hex "$out/bootloader.elf"
if ($LASTEXITCODE -ne 0) { throw "bin2hex failed" }

Select-String -Path "$out/bootloader.map" -Pattern "Total Program Memory|Total Data Memory" | ForEach-Object { "$Device ($processor) $($_.Line.Trim())" }
