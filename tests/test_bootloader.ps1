# Bootloader image verification.
#   - flash content only inside the bootloader block 0x01000000-0x01007FFF
#   - vector table at 0x01000000: SP in RAM, reset handler inside the block
#   - IFLASH0 commands run from RAM and call nothing in flash while the
#     panel is busy (lBL_FlashCommand in RAM, no BL/BLX instructions)
param (
    [ValidateSet("MTSH", "MTC")]
    [string]$Device  = "MTSH",
    [string]$ElfPath = "",
    [string]$Xc32Bin = "C:\Program Files\Microchip\xc32\v5.00\bin"
)

$ErrorActionPreference = "Stop"
if (-not $ElfPath) { $ElfPath = "c:\Microchip_Project\20260630_met_2.0.0_cryptoV4E5\apps\metering_demo\bootloader\build\$($Device.ToLower())\bootloader.elf" }
$readelf = Join-Path $Xc32Bin "xc32-readelf.exe"
$nm      = Join-Path $Xc32Bin "xc32-nm.exe"
$objdump = Join-Path $Xc32Bin "xc32-objdump.exe"
$BL_START = 0x01000000; $BL_END = 0x01008000

$fail = 0
function Check([bool]$ok, [string]$msg) {
    if ($ok) { Write-Host "  PASS: $msg" -ForegroundColor Green }
    else     { Write-Host "  FAIL: $msg" -ForegroundColor Red; $script:fail++ }
}
if (-not (Test-Path $ElfPath)) { Write-Host "FAIL: ELF not found: $ElfPath" -ForegroundColor Red; exit 1 }
Write-Host "ELF: $ElfPath"

Write-Host "[Test 1] Flash content inside the bootloader block"
$bad = 0
foreach ($line in (& $readelf -S -W $ElfPath)) {
    if ($line -match '^\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-f]{8})\s+[0-9a-f]+\s+([0-9a-f]+)\s+\S+\s+(\S*)') {
        $name = $Matches[1]; $type = $Matches[2]; $flags = $Matches[5]
        $addr = [Convert]::ToUInt32($Matches[3], 16); $size = [Convert]::ToUInt32($Matches[4], 16)
        if ($flags -notmatch 'A' -or $size -eq 0 -or $type -eq 'NOBITS') { continue }
        $inFlash = $addr -ge 0x01000000 -and $addr -lt 0x01200000
        if ($inFlash -and (($addr -lt $BL_START) -or (($addr + $size) -gt $BL_END))) {
            $bad++; Write-Host ("    {0} @0x{1:X8}+0x{2:X}" -f $name, $addr, $size) -ForegroundColor Red
        }
    }
}
Check ($bad -eq 0) "no flash section outside 0x01000000-0x01007FFF"

Write-Host "[Test 2] Vector table"
$words = @()
foreach ($line in (& $objdump -s --start-address=0x1000000 --stop-address=0x1000008 $ElfPath)) {
    if ($line -match '^\s*1000000\s+([0-9a-f]{8})\s+([0-9a-f]{8})') {
        $words = $Matches[1], $Matches[2] | ForEach-Object {
            $b = $_; [Convert]::ToUInt32($b.Substring(6,2) + $b.Substring(4,2) + $b.Substring(2,2) + $b.Substring(0,2), 16)
        }
    }
}
Check ($words.Count -eq 2) "vector table readable"
if ($words.Count -eq 2) {
    Check ($words[0] -gt 0x20000000 -and $words[0] -le 0x20080000) ("initial SP 0x{0:X8} in RAM" -f $words[0])
    Check (($words[1] -band 1) -eq 1 -and $words[1] -gt $BL_START -and $words[1] -lt $BL_END) ("reset handler 0x{0:X8} in bootloader" -f $words[1])
}

Write-Host "[Test 3] Flash command routine runs from RAM"
$sym = @{}
foreach ($line in (& $nm $ElfPath)) {
    if ($line -match '^([0-9a-f]{8})\s+\S\s+(\S+)$') { $sym[$Matches[2]] = [Convert]::ToUInt32($Matches[1], 16) }
}
$fc = $sym['lBL_FlashCommand']
Check ($null -ne $fc -and $fc -ge 0x20000000 -and $fc -lt 0x20080000) ("lBL_FlashCommand at 0x{0:X8} (RAM)" -f $fc)
$dis = & $objdump -d --disassemble=lBL_FlashCommand $ElfPath
$insns = @($dis | Select-String '^2[0-9a-f]{7}:\s')
Check ($insns.Count -gt 10) "disassembled $($insns.Count) RAM instructions"
$calls = @($dis | Select-String '\sblx?\s')
Check ($calls.Count -eq 0) "no calls out of lBL_FlashCommand ($($calls.Count))"
Check ($null -ne $sym['bl_install_pending'] -and $null -ne $sym['fwu_sha256_kick']) "installer and SHA-256 (with watchdog kick) linked"
Check ($null -ne $sym['SEFC0_Initialize'] -and $null -ne $sym['SEFC1_Initialize'] -and $null -ne $sym['DWDT_Initialize']) "Core0 Harmony SEFC0/SEFC1/DWDT init linked"

if ($fail -gt 0) { Write-Host "`n>>> BOOTLOADER: $fail FAILED <<<" -ForegroundColor Red; exit 1 }
Write-Host "`n>>> BOOTLOADER: ALL PASSED <<<" -ForegroundColor Green
exit 0
