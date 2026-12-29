param(
    [Parameter(Mandatory=$true)][string]$File,
    [string]$Port = "COM23",
    [int]$Baud = 115200,
    [uint32]$TargetId = 0,       # 0 = auto (any connected PIC32), 1 = PIC32CM_LS, 8 = PIC32CM_GC
    [uint32]$BaseAddr = 0,
    [string]$OutHex = ""         # Optional: write FXFW-packaged Intel HEX at 0x00009000 instead of sending
)

$ErrorActionPreference = "Stop"

# Convert .hex -> .bin if needed
if ($File.ToLower().EndsWith(".hex")) {
    $tmpBin = [System.IO.Path]::ChangeExtension($File, ".ota.bin")
    & "C:\microchip\xc32\bin\xc32-objcopy.exe" -I ihex -O binary $File $tmpBin
    if ($LASTEXITCODE -ne 0) { throw "xc32-objcopy failed on $File" }
    $payload = [System.IO.File]::ReadAllBytes($tmpBin)
    Remove-Item $tmpBin -ErrorAction SilentlyContinue
} else {
    $payload = [System.IO.File]::ReadAllBytes($File)
}

# Standard IEEE CRC-32 (unsigned uint64 arithmetic for PowerShell 5.1)
[uint64]$crc = 4294967295
[uint64]$poly = 3988292384
foreach ($b in $payload) {
    $crc = $crc -bxor [uint64]$b
    for ($i = 0; $i -lt 8; $i++) {
        if (($crc -band 1) -ne 0) { $crc = ($crc -shr 1) -bxor $poly }
        else { $crc = $crc -shr 1 }
    }
}
[uint32]$crc = [uint32](($crc -bxor 4294967295) -band 4294967295)

if ($OutHex -ne "") {
    # Build 32-byte fw_store_hdr_t + payload placed at 0x00009000
    $hdr = New-Object System.Collections.Generic.List[byte]
    $hdr.AddRange([System.Text.Encoding]::ASCII.GetBytes("FXFW"))
    $hdr.AddRange([BitConverter]::GetBytes([uint32]1))             # version
    $hdr.AddRange([BitConverter]::GetBytes([uint32]$TargetId))     # target_id
    $hdr.AddRange([BitConverter]::GetBytes([uint32]$BaseAddr))     # base_addr
    $hdr.AddRange([BitConverter]::GetBytes([uint32]$payload.Length))
    $hdr.AddRange([BitConverter]::GetBytes([uint32]$crc))
    $hdr.AddRange([BitConverter]::GetBytes([uint32]0x52454144))    # "READ"
    $hdr.AddRange([BitConverter]::GetBytes([uint32]::MaxValue))    # reserved = 0xFFFFFFFF
    $full = $hdr.ToArray() + $payload

    $tmpRaw = [System.IO.Path]::ChangeExtension($OutHex, ".raw.bin")
    [System.IO.File]::WriteAllBytes($tmpRaw, $full)
    & "C:\microchip\xc32\bin\xc32-objcopy.exe" -I binary -O ihex --change-addresses 0x9000 $tmpRaw $OutHex
    Remove-Item $tmpRaw -ErrorAction SilentlyContinue
    Write-Host ("Wrote {0}: addr=0x00009000, total={1} B (payload={2} B, CRC=0x{3:X8})" -f $OutHex, $full.Length, $payload.Length, $crc)
    exit 0
}

# Build 20-byte UART OTA frame header: "FXFW" + target_id + base_addr + size + crc32
$frame = New-Object System.Collections.Generic.List[byte]
$frame.AddRange([System.Text.Encoding]::ASCII.GetBytes("FXFW"))
$frame.AddRange([BitConverter]::GetBytes([uint32]$TargetId))
$frame.AddRange([BitConverter]::GetBytes([uint32]$BaseAddr))
$frame.AddRange([BitConverter]::GetBytes([uint32]$payload.Length))
$frame.AddRange([BitConverter]::GetBytes([uint32]$crc))
$frame.AddRange($payload)
$bytes = $frame.ToArray()

Write-Host ("Sending {0} B payload (CRC=0x{1:X8}) to {2} @ {3}..." -f $payload.Length, $crc, $Port, $Baud)
$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, "None", 8, "One"
$sp.DtrEnable = $true
$sp.RtsEnable = $true
$sp.Open()
try {
    # Send in 64-byte paced chunks so host has time to commit 64B flash pages cleanly
    for ($off = 0; $off -lt $bytes.Length; $off += 64) {
        $n = [Math]::Min(64, $bytes.Length - $off)
        $sp.Write($bytes, $off, $n)
        Start-Sleep -Milliseconds 15
    }
    Start-Sleep -Milliseconds 1500
    $reply = $sp.ReadExisting()
    if ($reply) { Write-Host $reply }
} finally {
    $sp.Close()
}
