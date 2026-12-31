# Waits for an authenticated "OFF" request on the home network, then shuts Windows down.
# Protocol: server sends "PCPWR1 <nonce>", client replies "OFF <HMAC-SHA256(key, nonce:OFF)>".
# The key never crosses the network, and each nonce works once, so a request can't be replayed.
param(
    [string]$KeyFile = (Join-Path $PSScriptRoot 'key.txt'),
    [string]$LogFile = (Join-Path $PSScriptRoot 'listener.log'),
    [string]$BindAddress = '0.0.0.0',
    [int]$Port = 8765,
    [int]$DelaySeconds = 0,
    [switch]$TestMode
)
$ErrorActionPreference = 'Stop'

function Write-Log([string]$Text) {
    if ((Test-Path $LogFile) -and (Get-Item $LogFile).Length -gt 1MB) { Remove-Item $LogFile -Force }
    Add-Content -Path $LogFile -Value ('{0:yyyy-MM-dd HH:mm:ss} {1}' -f (Get-Date), $Text) -Encoding UTF8
}

function ConvertTo-Hex([byte[]]$Bytes) { -join ($Bytes | ForEach-Object { $_.ToString('x2') }) }

# Reads one short line, giving up at an overall deadline so a client can't hold the listener.
function Read-ShortLine($Stream, [int]$TimeoutMs) {
    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMs)
    $text = ''
    while ($text.Length -lt 128) {
        $left = [int]($deadline - [DateTime]::UtcNow).TotalMilliseconds
        if ($left -le 0) { return $null }
        $Stream.ReadTimeout = $left
        $b = $Stream.ReadByte()
        if ($b -lt 0) { return $null }
        if ($b -eq 10) { return $text.Trim() }
        $text += [char]$b
    }
    return $null
}

$key = (Get-Content $KeyFile -Raw).Trim()
if ($key.Length -lt 32) { throw "Key in $KeyFile is missing or too short." }
$hmac = New-Object System.Security.Cryptography.HMACSHA256 (,[Text.Encoding]::ASCII.GetBytes($key))
$rng = [Security.Cryptography.RandomNumberGenerator]::Create()

$listener = New-Object System.Net.Sockets.TcpListener ([Net.IPAddress]::Parse($BindAddress)), $Port
$listener.Start()
Write-Log "Listening on ${BindAddress}:$Port (TestMode=$TestMode)"

while ($true) {
    $client = $listener.AcceptTcpClient()
    try {
        $client.SendTimeout = 2000
        $stream = $client.GetStream()
        $nonceBytes = New-Object byte[] 16
        $rng.GetBytes($nonceBytes)
        $nonce = ConvertTo-Hex $nonceBytes
        $hello = [Text.Encoding]::ASCII.GetBytes("PCPWR1 $nonce`n")
        $stream.Write($hello, 0, $hello.Length)

        $line = Read-ShortLine $stream 3000
        if (-not $line) { continue }   # status check only

        $expected = 'OFF ' + (ConvertTo-Hex $hmac.ComputeHash([Text.Encoding]::ASCII.GetBytes("${nonce}:OFF")))
        # Compare every character so timing doesn't reveal a partial match.
        $diff = $line.Length -bxor $expected.Length
        for ($i = 0; $i -lt [Math]::Min($line.Length, $expected.Length); $i++) {
            $diff = $diff -bor ([int]$line[$i] -bxor [int]$expected[$i])
        }
        $from = $client.Client.RemoteEndPoint
        if ($diff -ne 0) {
            Write-Log "Rejected request from $from"
            $reply = "DENIED`n"
        } elseif ($TestMode) {
            Write-Log "TEST: valid shutdown request from $from (not shutting down)"
            $reply = "OK`n"
        } else {
            Write-Log "Shutdown requested by $from"
            & "$env:SystemRoot\System32\shutdown.exe" /s /f /t $DelaySeconds /c "Google Home asked this PC to shut down. To cancel, run: shutdown /a"
            # 1190 = a shutdown is already scheduled
            if ($LASTEXITCODE -eq 0 -or $LASTEXITCODE -eq 1190) { $reply = "OK`n" }
            else { Write-Log "shutdown.exe failed with code $LASTEXITCODE"; $reply = "FAILED`n" }
        }
        $out = [Text.Encoding]::ASCII.GetBytes($reply)
        $stream.Write($out, 0, $out.Length)
    } catch [System.IO.IOException] {
        # Client timed out or disconnected; normal for status checks.
    } catch {
        Write-Log "Error: $($_.Exception.Message)"
    } finally {
        $client.Close()
    }
}
