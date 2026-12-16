# Sends Wi-Fi and API keys to Gene over USB serial. Keys are typed hidden and stored only on the board (NVS).
# Usage:  powershell -ExecutionPolicy Bypass -File setup_gene.ps1 [-Port COM13]
param([string]$Port = "COM13")

function Read-Secret([string]$prompt) {
  $s = Read-Host $prompt -AsSecureString
  [Runtime.InteropServices.Marshal]::PtrToStringAuto([Runtime.InteropServices.Marshal]::SecureStringToBSTR($s))
}

$ssid = Read-Host "Wi-Fi name (2.4 GHz)"
$pass = Read-Secret "Wi-Fi password"
$anth = Read-Secret "Anthropic API key (sk-ant-...)"
$elev = Read-Secret "ElevenLabs API key"
$voice = Read-Host "ElevenLabs voice ID [Enter = keep the current one; Gene's is 17emZEdpFxzVxRKIMpMN]"
$tz   = Read-Host "Time zone, POSIX form [Enter = CST6CDT,M3.2.0,M11.1.0 (US Central)]"
if (-not $tz) { $tz = "CST6CDT,M3.2.0,M11.1.0" }

$p = New-Object System.IO.Ports.SerialPort $Port, 115200
$p.DtrEnable = $false; $p.RtsEnable = $false   # don't reset the board
$p.Open()
foreach ($kv in @(@("wifi_ssid", $ssid), @("wifi_pass", $pass), @("anthropic", $anth), @("eleven", $elev), @("voice", $voice.Trim()), @("tz", $tz))) {
  if ($kv[1]) { $p.Write("set $($kv[0]) $($kv[1])`n"); Start-Sleep -Milliseconds 300 }
}
Start-Sleep -Milliseconds 500
Write-Host ($p.ReadExisting())
$p.Write("reboot`n")
$p.Close()
Write-Host "Gene is rebooting. He'll say hello once he's on Wi-Fi."
