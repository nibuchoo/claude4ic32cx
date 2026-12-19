# Flash partition verification (TDD) for block update.
# Checks the linked ELF: every allocated flash section must sit entirely inside
# its own block.
#
#   Block            Start        End (excl.)  Allowed sections
#   Bootloader       0x01000000   0x01008000   .boot_stub (only when stub enabled)
#   Core0 App        0x01008000   0x01070000   everything else
#   DLMS             0x01070000   0x010C0000   .dlms (app_dlms.o code, linked with Core0)
#   Core1 Metrology  0x010C0000   0x010D0000   .core1_metrology
#   Reserved         0x010D0000   0x01100000   (nothing)
# Core0 and DLMS are one image (updated together) and share RAM 0x20000000-0x2007FFFF.
param (
    [ValidateSet("MTSH", "MTC")]
    [string]$Target = "MTSH",
    [string]$Xc32Bin = "C:\Program Files\Microchip\xc32\v5.00\bin",
    # Set when the image was linked with -DBOOTLOADER_PRESENT (no boot stub expected)
    [switch]$BootloaderPresent
)

$ErrorActionPreference = "Stop"
$root = "c:\Microchip_Project\20260630_met_2.0.0_cryptoV4E5\apps\metering_demo"
if ($Target -eq "MTSH") {
    $ElfPath = "$root\MTSH_metering_demo_v2_20260630.X\dist\pic32cxmtsh_db\production\MTSH_metering_demo_v2_20260630.X.production.elf"
} else {
    $ElfPath = (Get-ChildItem "$root\MTC_*.X\dist\pic32cxmtc_db\production\*.production.elf" | Select-Object -First 1).FullName
}
$readelf = Join-Path $Xc32Bin "xc32-readelf.exe"
$nm      = Join-Path $Xc32Bin "xc32-nm.exe"
$objdump = Join-Path $Xc32Bin "xc32-objdump.exe"

$blocks = @(
    @{ Name = "Bootloader";      Start = 0x01000000; End = 0x01008000 },
    @{ Name = "Core0 App";       Start = 0x01008000; End = 0x01070000 },
    @{ Name = "DLMS";            Start = 0x01070000; End = 0x010C0000 },
    @{ Name = "Core1 Metrology"; Start = 0x010C0000; End = 0x010D0000 },
    @{ Name = "Reserved";        Start = 0x010D0000; End = 0x01100000 }
)
function Get-ExpectedBlock([string]$section) {
    switch ($section) {
        ".boot_stub"       { "Bootloader" }
        ".core1_metrology" { "Core1 Metrology" }
        ".dlms"            { "DLMS" }
        default            { "Core0 App" }
    }
}

$fail = 0
function Check([bool]$ok, [string]$msg) {
    if ($ok) { Write-Host "  PASS: $msg" -ForegroundColor Green }
    else     { Write-Host "  FAIL: $msg" -ForegroundColor Red; $script:fail++ }
}

if (-not (Test-Path $ElfPath)) { Write-Host "FAIL: ELF not found: $ElfPath" -ForegroundColor Red; exit 1 }
Write-Host "ELF: $ElfPath"

# --- 1. Section placement -------------------------------------------------
Write-Host "[Test 1] Every allocated flash section lies inside its own block"
$sections = @()
foreach ($line in (& $readelf -S -W $ElfPath)) {
    if ($line -match '^\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-f]{8})\s+[0-9a-f]+\s+([0-9a-f]+)\s+\S+\s+(\S*)') {
        $name = $Matches[1]; $type = $Matches[2]; $flags = $Matches[5]
        $addr = [Convert]::ToUInt32($Matches[3], 16)
        $size = [Convert]::ToUInt32($Matches[4], 16)
        if ($flags -match 'A' -and $type -ne 'NOBITS' -and $size -gt 0 -and
            $addr -ge 0x01000000 -and $addr -lt 0x01200000) {
            $sections += [pscustomobject]@{ Name = $name; Addr = $addr; Size = $size }
        }
    }
}
Check ($sections.Count -gt 0) "found $($sections.Count) flash sections"
$bad = 0
foreach ($s in $sections) {
    $want = $blocks | Where-Object { $_.Name -eq (Get-ExpectedBlock $s.Name) }
    if ($s.Addr -lt $want.Start -or ($s.Addr + $s.Size) -gt $want.End) {
        $bad++
        if ($bad -le 10) { Write-Host ("    {0} @0x{1:X8}+0x{2:X} not inside {3} [0x{4:X8},0x{5:X8})" -f
            $s.Name, $s.Addr, $s.Size, $want.Name, $want.Start, $want.End) -ForegroundColor Red }
    }
}
Check ($bad -eq 0) "no section crosses or leaks into another block ($bad violations)"

# --- 2. Fixed symbols -----------------------------------------------------
Write-Host "[Test 2] Fixed entry points"
$sym = @{}
foreach ($line in (& $nm $ElfPath)) {
    if ($line -match '^([0-9a-f]{8})\s+\S\s+(\S+)$') { $sym[$Matches[2]] = [Convert]::ToUInt32($Matches[1], 16) }
}
Check ($sym['__svectors']          -eq 0x01008000) "Core0 vector table at 0x01008000"
Check ($sym['core1_image_header']  -eq 0x010C0000) "core1_image_header at 0x010C0000"
Check ($sym['met_bin_start']       -eq 0x010C0020) "core1 payload at header + 0x20"
Check (-not $sym.ContainsKey('g_api_table')) "API table removed (no g_api_table)"

# --- 2b. DLMS code sits in its own block ----------------------------------
Write-Host "[Test 2b] app_dlms.o code in the DLMS block (0x01070000-0x010BFFFF)"
Check (@($sections | Where-Object { $_.Name -eq ".dlms" }).Count -eq 1) ".dlms section present"
$dlmsFn = @()
foreach ($line in (& $nm $ElfPath)) {
    if ($line -match '^([0-9a-f]{8})\s+[Tt]\s+(l?APP_DLMS_\S+)$') {
        $dlmsFn += [pscustomobject]@{ Name = $Matches[2]; Addr = [Convert]::ToUInt32($Matches[1], 16) }
    }
}
Check ($dlmsFn.Name -contains "APP_DLMS_Initialize" -and $dlmsFn.Name -contains "APP_DLMS_Tasks") "APP_DLMS_Initialize / APP_DLMS_Tasks linked"
$outside = @($dlmsFn | Where-Object { $_.Addr -lt 0x01070000 -or $_.Addr -ge 0x010C0000 })
foreach ($f in $outside) { Write-Host ("    {0} @0x{1:X8} outside DLMS block" -f $f.Name, $f.Addr) -ForegroundColor Red }
Check ($outside.Count -eq 0) "all $($dlmsFn.Count) DLMS functions inside the DLMS block"

# --- 2c. Core0 + DLMS RAM inside IRAM0 ---------------------------------------
Write-Host "[Test 2c] Core0 + DLMS RAM inside 0x20000000-0x2007FFFF"
$ramBad = 0
foreach ($line in (& $readelf -S -W $ElfPath)) {
    if ($line -match '^\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+(2[0-9a-f]{7})\s+[0-9a-f]+\s+([0-9a-f]+)\s+\S+\s+(\S*)') {
        $n = $Matches[1]; $a = [Convert]::ToUInt32($Matches[2], 16); $z = [Convert]::ToUInt32($Matches[3], 16)
        if ($a -lt 0x20000000 -or ($a + $z) -gt 0x20080000) {
            $ramBad++; Write-Host ("    {0} @0x{1:X8}+0x{2:X} outside IRAM0" -f $n, $a, $z) -ForegroundColor Red
        }
    }
}
Check ($ramBad -eq 0) "no RAM section outside IRAM0"
Check ($sym['_stack'] -gt 0x20070000 -and $sym['_stack'] -le 0x20080000) ("stack top _stack = 0x{0:X8} uses the full 512 KB" -f $sym['_stack'])

# --- 3. Boot stub (only when built without BOOTLOADER_PRESENT) -------------
Write-Host "[Test 3] Boot stub at 0x01000000 hands reset to Core0"
if ($BootloaderPresent) {
    Check (-not ($sections.Name -contains ".boot_stub")) "no boot stub when bootloader is present"
} else {
    Check ($sections.Name -contains ".boot_stub") ".boot_stub present"
    $words = @()
    foreach ($line in (& $objdump -s -j .boot_stub $ElfPath)) {
        if ($line -match '^\s*1000000\s+([0-9a-f]{8})\s+([0-9a-f]{8})') {
            # objdump prints bytes in memory order; convert little-endian words
            $words = $Matches[1], $Matches[2] | ForEach-Object {
                $b = $_; [Convert]::ToUInt32($b.Substring(6,2) + $b.Substring(4,2) + $b.Substring(2,2) + $b.Substring(0,2), 16)
            }
        }
    }
    Check ($words.Count -eq 2) "boot stub contains 2 words"
    if ($words.Count -eq 2) {
        Check ($words[0] -eq $sym['_stack']) ("initial SP = _stack (0x{0:X8})" -f $words[0])
        Check (($words[1] -band 0xFFFFFFFE) -eq ($sym['Reset_Handler'] -band 0xFFFFFFFE) -and ($words[1] -band 1)) ("reset vector = Reset_Handler|1 (0x{0:X8})" -f $words[1])
    }
}

if ($fail -gt 0) { Write-Host "`n>>> FLASH PARTITION: $fail FAILED <<<" -ForegroundColor Red; exit 1 }
Write-Host "`n>>> FLASH PARTITION: ALL PASSED <<<" -ForegroundColor Green
exit 0
