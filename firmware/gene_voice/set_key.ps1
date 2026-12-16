# Replaces ONE setting on Gene (default: the Anthropic API key) without touching the others.
# Usage:  powershell -ExecutionPolicy Bypass -File set_key.ps1                 (Anthropic key)
#         powershell -ExecutionPolicy Bypass -File set_key.ps1 -Name eleven    (or wifi_ssid, wifi_pass, voice, tz)
param([string]$Name = "anthropic", [string]$Port = "COM13")

$s = Read-Host "New value for '$Name' (hidden)" -AsSecureString
$v = ([Runtime.InteropServices.Marshal]::PtrToStringAuto([Runtime.InteropServices.Marshal]::SecureStringToBSTR($s))).Trim()
if (-not $v) { Write-Host "Nothing entered; no change."; exit 1 }

$p = New-Object System.IO.Ports.SerialPort $Port, 115200
$p.DtrEnable = $false; $p.RtsEnable = $false   # don't reset the board
$p.Open()
$p.ReadExisting() | Out-Null
$p.Write("set $Name $v`n")
$reply = ""; $sw = [Diagnostics.Stopwatch]::StartNew()
while ($sw.ElapsedMilliseconds -lt 30000 -and $reply -notmatch "ok $Name") { $reply += $p.ReadExisting(); Start-Sleep -Milliseconds 100 }
$p.Close()
if ($reply -match "ok $Name \((\d+) chars\)") { Write-Host "Gene stored '$Name' ($($Matches[1]) characters; you typed $($v.Length))." }
else { Write-Host "No confirmation from Gene (busy or wrong port). Try again in a moment." }
