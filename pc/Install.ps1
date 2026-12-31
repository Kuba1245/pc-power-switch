# Run as administrator. Installs the shutdown listener; use -Uninstall to remove it.
param([switch]$Uninstall)
$ErrorActionPreference = 'Stop'
$name = 'PcPowerListener'
$dir  = Join-Path $env:ProgramFiles 'PcPower'
$port = 8765

$me = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw 'Run this as administrator.' }

if (Get-ScheduledTask -TaskName $name -ErrorAction SilentlyContinue) {
    Stop-ScheduledTask -TaskName $name
    Unregister-ScheduledTask -TaskName $name -Confirm:$false
}
Get-NetFirewallRule -Name $name -ErrorAction SilentlyContinue | Remove-NetFirewallRule
if ($Uninstall) {
    if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
    Write-Host 'Removed.'
    return
}

# Program Files is writable by admins only, which matters because this runs as SYSTEM.
New-Item -ItemType Directory -Force $dir | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'PcPowerListener.ps1') $dir -Force

# Reuse an existing key so reinstalling doesn't require reflashing the ESP32.
$keyFile = Join-Path $dir 'key.txt'
if (-not (Test-Path $keyFile)) {
    $bytes = New-Object byte[] 32
    [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
    -join ($bytes | ForEach-Object { $_.ToString('x2') }) | Set-Content $keyFile -Encoding ASCII
}
& icacls.exe $keyFile /inheritance:r /grant:r '*S-1-5-18:F' '*S-1-5-32-544:F' | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Could not restrict access to the key file.' }
$key = (Get-Content $keyFile -Raw).Trim()
$secrets = Join-Path (Split-Path $PSScriptRoot) 'PcPowerSwitch\secrets.h'
"#pragma once`r`n// Shared with the PC listener. Keep private.`r`n#define PC_KEY `"$key`"" | Set-Content $secrets -Encoding ASCII

New-NetFirewallRule -Name $name -DisplayName 'PC Power listener (home network only)' -Direction Inbound `
    -Action Allow -Protocol TCP -LocalPort $port -RemoteAddress LocalSubnet -Profile Private | Out-Null

$action = New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" `
    -Argument "-NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$dir\PcPowerListener.ps1`""
$settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit ([TimeSpan]::Zero) -RestartCount 999 `
    -RestartInterval (New-TimeSpan -Minutes 1) -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
Register-ScheduledTask -TaskName $name -Action $action -Trigger (New-ScheduledTaskTrigger -AtStartup) `
    -Settings $settings -User 'SYSTEM' -RunLevel Highest | Out-Null
Start-ScheduledTask -TaskName $name

for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 500
    if (Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue) {
        Write-Host "Installed and listening on port $port. ESP32 key written to $secrets" -ForegroundColor Green
        return
    }
}
throw "Installed, but nothing is listening. Check $dir\listener.log"
