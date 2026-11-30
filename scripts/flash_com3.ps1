param(
    [string]$PortName = "COM3",
    [string]$BinPath = "C:\Users\28705\.gemini\antigravity\scratch\stm32h750-mac-screen\Output\atk_h750.bin"
)

$ErrorActionPreference = "Stop"
$bytes = [System.IO.File]::ReadAllBytes($BinPath)
Write-Host "Loaded $($bytes.Length) bytes from $BinPath"

$sp = New-Object System.IO.Ports.SerialPort $PortName, 115200, ([System.IO.Ports.Parity]::Even), 8, ([System.IO.Ports.StopBits]::One)
$sp.ReadTimeout = 5000
$sp.WriteTimeout = 3000
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.Open()
$sp.DiscardInBuffer()
$sp.DiscardOutBuffer()

function Read-Ack([string]$step) {
    $b = $sp.ReadByte()
    if ($b -ne 0x79) {
        throw "Step '$step' expected ACK (0x79), got 0x$($b.ToString('X2'))"
    }
}

try {
    # 1. Sync (0x7F -> 0x79)
    $sp.Write([byte[]]@(0x7F), 0, 1)
    $r = $sp.ReadByte()
    if ($r -eq 0x1F) {
        # Already synced, test with GetVersion (0x01, 0xFE)
        $sp.Write([byte[]]@(0x01, 0xFE), 0, 2)
        Read-Ack "GetVersion"
        for ($k = 0; $k -lt 4; $k++) { [void]$sp.ReadByte() }
    } elseif ($r -ne 0x79) {
        throw "Sync failed: got 0x$($r.ToString('X2'))"
    }
    Write-Host "Bootloader synced on $PortName"

    # 2. Extended Erase Sector 0 (128KB Bank 1)
    $sp.Write([byte[]]@(0x44, 0xBB), 0, 2)
    Read-Ack "ExtEraseCmd"
    # N = 0 (1 page): 0x00 0x00, Page 0: 0x00 0x00, Checksum: 0x00
    $sp.Write([byte[]]@(0x00, 0x00, 0x00, 0x00, 0x00), 0, 5)
    Read-Ack "ExtEraseSector0"
    Write-Host "Erased Sector 0 (128KB)"

    # 3. Write Memory in 256-byte chunks
    $baseAddr = [uint32]0x08000000
    $offset = 0
    $chunkSize = 256
    while ($offset -lt $bytes.Length) {
        $rem = $bytes.Length - $offset
        $take = if ($rem -ge $chunkSize) { $chunkSize } else { $rem }
        $padded = [int]([Math]::Ceiling($take / 4.0) * 4)
        $buf = New-Object byte[] $padded
        for ($i = 0; $i -lt $padded; $i++) { $buf[$i] = 0xFF }
        [Array]::Copy($bytes, $offset, $buf, 0, $take)

        $sp.Write([byte[]]@(0x31, 0xCE), 0, 2)
        Read-Ack "WriteCmd@$offset"

        $addr = $baseAddr + [uint32]$offset
        $a0 = [byte](($addr -shr 24) -band 0xFF)
        $a1 = [byte](($addr -shr 16) -band 0xFF)
        $a2 = [byte](($addr -shr 8) -band 0xFF)
        $a3 = [byte]($addr -band 0xFF)
        $ac = [byte]($a0 -bxor $a1 -bxor $a2 -bxor $a3)
        $sp.Write([byte[]]@($a0, $a1, $a2, $a3, $ac), 0, 5)
        Read-Ack "WriteAddr@$offset"

        $lenByte = [byte]($padded - 1)
        $csum = $lenByte
        for ($i = 0; $i -lt $padded; $i++) { $csum = $csum -bxor $buf[$i] }
        $pkt = New-Object byte[] ($padded + 2)
        $pkt[0] = $lenByte
        [Array]::Copy($buf, 0, $pkt, 1, $padded)
        $pkt[$padded + 1] = [byte]$csum
        $sp.Write($pkt, 0, $pkt.Length)
        Read-Ack "WriteData@$offset"

        $offset += $take
        if (($offset % 16384) -eq 0 -or $offset -ge $bytes.Length) {
            Write-Host "Flashed $offset / $($bytes.Length) bytes"
        }
    }

    Write-Host "FLASH_SUCCESS"
} finally {
    if ($sp.IsOpen) { $sp.Close() }
}
