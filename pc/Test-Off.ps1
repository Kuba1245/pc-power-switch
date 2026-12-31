# Sends the same "off" request the ESP32 sends. Against the installed listener this REALLY shuts the PC down.
param([Parameter(Mandatory)][string]$Key, [string]$Address = '127.0.0.1', [int]$Port = 8765)
$client = New-Object Net.Sockets.TcpClient $Address, $Port
try {
    $client.ReceiveTimeout = 5000
    $stream = $client.GetStream()
    $reader = New-Object IO.StreamReader $stream
    $nonce = $reader.ReadLine().Split(' ')[1]
    $hmac = New-Object Security.Cryptography.HMACSHA256 (,[Text.Encoding]::ASCII.GetBytes($Key))
    $mac = -join ($hmac.ComputeHash([Text.Encoding]::ASCII.GetBytes("${nonce}:OFF")) | ForEach-Object { $_.ToString('x2') })
    $msg = [Text.Encoding]::ASCII.GetBytes("OFF $mac`n")
    $stream.Write($msg, 0, $msg.Length)
    $reader.ReadLine()
} finally { $client.Close() }
