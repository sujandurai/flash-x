param(
    [ValidateSet("PIC32CM_LS","PIC32CM_LE","SAM_L11","SAM_L10","PIC32CM_MC_JH","SAM_D21","SAM_D51","AVR_TINY_MEGA","AVR_DX","PIC18F_Q","PIC16F1")]
    [string]$Target = "PIC32CM_LS",
    [string]$HexFile = "",
    [switch]$RebuildHost
)

$ErrorActionPreference = "Stop"
$dir     = Split-Path -Parent $MyInvocation.MyCommand.Path
$cc      = "C:\microchip\xc32\bin\xc32-gcc.exe"
$objcopy = "C:\microchip\xc32\bin\xc32-objcopy.exe"
$size    = "C:\microchip\xc32\bin\xc32-size.exe"
$dfp     = "C:/Program Files/Microchip/MPLABX/v6.30/packs/Microchip/PIC32CM-LS_DFP/1.3.278/PIC32CM-LS00"
$cmsis   = "C:/Users/Admin/.mchp_packs/ARM/CMSIS/5.8.0/CMSIS/Core/Include"
$sbDir   = Join-Path $dir "slave_blink"
$binPath = Join-Path $sbDir "blink.bin"

if ($HexFile -ne "") {
    if (-not (Test-Path $HexFile)) { throw "Hex file not found: $HexFile" }
    $tmpBin = Join-Path $sbDir "$($Target.ToLower()).bin"
    & $objcopy -I ihex -O binary $HexFile $tmpBin
    if ($LASTEXITCODE -ne 0) { throw "xc32-objcopy failed converting $HexFile" }
    $binPath = $tmpBin
} elseif ($Target -eq "PIC32CM_LS") {
    & $cc "-mprocessor=PIC32CM5164LS00048" "-mdfp=$dfp" -Os -g0 -ffunction-sections -fdata-sections -Wall -Wextra `
      "-I$cmsis" `
      "-Wl,--gc-sections,-DSECURE,-DBOOTPROT_SIZE=0,-DAS_SIZE=0x40000,-DANSC_SIZE=0,-DRS_SIZE=0x8000" `
      (Join-Path $sbDir "main.c") -o (Join-Path $sbDir "blink.elf")
    if ($LASTEXITCODE -ne 0) { throw "Slave build failed" }
    & $objcopy -O ihex -R ".config_*" (Join-Path $sbDir "blink.elf") (Join-Path $sbDir "blink.hex")
    & $objcopy -O binary -R ".config_*" (Join-Path $sbDir "blink.elf") $binPath
} else {
    throw "Please specify -HexFile <path> for target '$Target'."
}

$bytes = [System.IO.File]::ReadAllBytes($binPath)

if ($Target -eq "PIC32CM_LS") {
    $outHeader = Join-Path $dir "slave_firmware.h"
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine("/* Auto-generated from $binPath — DO NOT EDIT MANUALLY */")
    [void]$sb.AppendLine("#ifndef SLAVE_FIRMWARE_H")
    [void]$sb.AppendLine("#define SLAVE_FIRMWARE_H")
    [void]$sb.AppendLine("#include <stdint.h>")
    [void]$sb.AppendLine("#define SLAVE_FW_BASE_ADDR   (0x00000000UL)")
    [void]$sb.AppendLine("#define SLAVE_FW_SIZE        ($($bytes.Length)UL)")
    [void]$sb.AppendLine("/* Placed explicitly inside dedicated fw_store partition (0x00009000) */")
    [void]$sb.AppendLine("__attribute__((section(`".fw_store.ls00`"), aligned(4), used))")
    [void]$sb.AppendLine("static const uint8_t slave_fw_bin[SLAVE_FW_SIZE] = {")
    for ($i = 0; $i -lt $bytes.Length; $i += 12) {
        $end = [Math]::Min($i + 12, $bytes.Length)
        $line = "    "
        for ($j = $i; $j -lt $end; $j++) {
            $line += ("0x{0:X2}" -f $bytes[$j])
            if ($j -lt ($bytes.Length - 1)) { $line += ", " }
        }
        [void]$sb.AppendLine($line)
    }
    [void]$sb.AppendLine("};")
    [void]$sb.AppendLine("#endif /* SLAVE_FIRMWARE_H */")
    [System.IO.File]::WriteAllText($outHeader, $sb.ToString())
    Write-Host "Updated slave_firmware.h ($($bytes.Length) bytes)"
} else {
    $hdrDir = Join-Path $dir "fw_slots"
    New-Item -ItemType Directory -Force -Path $hdrDir | Out-Null
    $slotFile = Join-Path $hdrDir "fw_$($Target.ToLower()).h"
    $arrName = "fw_$($Target.ToLower())_bin"
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine("/* Auto-generated for $Target from $HexFile */")
    [void]$sb.AppendLine("#include <stdint.h>")
    [void]$sb.AppendLine("static const uint8_t ${arrName}[$($bytes.Length)] = {")
    for ($i = 0; $i -lt $bytes.Length; $i += 12) {
        $end = [Math]::Min($i + 12, $bytes.Length)
        $line = "    "
        for ($j = $i; $j -lt $end; $j++) {
            $line += ("0x{0:X2}" -f $bytes[$j])
            if ($j -lt ($bytes.Length - 1)) { $line += ", " }
        }
        [void]$sb.AppendLine($line)
    }
    [void]$sb.AppendLine("};")
    [void]$sb.AppendLine("#define FW_${Target}_DATA ${arrName}")
    [void]$sb.AppendLine("#define FW_${Target}_LEN  ($($bytes.Length)UL)")
    [System.IO.File]::WriteAllText($slotFile, $sb.ToString())

    # Regenerate master fw_slots_extra.h including every generated slot header
    $master = New-Object System.Text.StringBuilder
    [void]$master.AppendLine("/* Auto-generated master include for extra firmware slots */")
    [void]$master.AppendLine("#ifndef FW_SLOTS_EXTRA_H")
    [void]$master.AppendLine("#define FW_SLOTS_EXTRA_H")
    Get-ChildItem $hdrDir -Filter "fw_*.h" | Sort-Object Name | ForEach-Object {
        [void]$master.AppendLine("#include `"fw_slots/$($_.Name)`"")
    }
    [void]$master.AppendLine("#endif /* FW_SLOTS_EXTRA_H */")
    [System.IO.File]::WriteAllText((Join-Path $dir "fw_slots_extra.h"), $master.ToString())
    Write-Host "Updated fw_slots_extra.h with $Target ($($bytes.Length) bytes)"
}

if ($RebuildHost) {
    $outDir = Join-Path $dir "dist\default\production"
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    & $cc "-mprocessor=PIC32CM5164LS00048" "-mdfp=$dfp" -O1 -g -ffunction-sections -fdata-sections -Wall -Wextra `
      "-I$dir" "-I$cmsis" `
      "-T$(Join-Path $dir 'FLASH_X_partitioned.ld')" `
      "-Wl,--gc-sections,-DSECURE,-DBOOTPROT_SIZE=0,-DAS_SIZE=0x40000,-DANSC_SIZE=0,-DRS_SIZE=0x8000,-Map=$(Join-Path $outDir 'FLASH_X.X.production.map')" `
      (Join-Path $dir "newmain.c") (Join-Path $dir "fw_registry.c") (Join-Path $dir "fw_store.c") `
      (Join-Path $dir "uart_ota.c") (Join-Path $dir "swd.c") (Join-Path $dir "pic32cm_prog.c") `
      (Join-Path $dir "gc00_prog.c") (Join-Path $dir "uart_log.c") `
      -o (Join-Path $outDir "FLASH_X.X.production.elf")
    if ($LASTEXITCODE -ne 0) { throw "Host build failed" }
    & "C:\microchip\xc32\bin\xc32-bin2hex.exe" (Join-Path $outDir "FLASH_X.X.production.elf")
    & $size (Join-Path $outDir "FLASH_X.X.production.elf")
}
