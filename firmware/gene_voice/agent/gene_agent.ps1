# Gene's screen agent (Windows). Runs as the current user, no install, no admin.
# Gene carries this file on the little USB drive it presents, and can launch it itself by typing:
#     powershell -ExecutionPolicy Bypass -WindowStyle Hidden -File <drive>\gene_agent.ps1
# It opens Gene's own USB serial port (the same cable) and answers screen requests. Keyboard and mouse
# are driven by Gene directly over USB HID, so this agent only has to be Gene's eyes.
#
# Protocol over the serial link (Gene -> agent is a line starting with @@; agent -> Gene is a framed reply):
#   @@PING                         -> "@@PONG <screenW>x<screenH>\n"
#   @@SHOT [maxWidth] [quality]    -> "@@IMG <bytes> <w> <h>\n" then <bytes> raw JPEG   (primary screen)
#   @@SHOTALL [maxWidth] [quality] -> same, but all monitors (the whole virtual desktop)
#   @@BYE                          -> exits
# Anything not starting with @@ (Gene's own debug logs) is ignored.
param([string]$Port = "", [int]$Baud = 115200)

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

function Find-GenePort {
  # Gene's USB serial shows up with VID 303A (Espressif). Pick the COM port whose device has it.
  $m = Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue |
       Where-Object { $_.Name -match 'COM\d+' -and ($_.DeviceID -match 'VID_303A' -or $_.Name -match 'Gene') } |
       Select-Object -First 1
  if ($m -and $m.Name -match '(COM\d+)') { return $Matches[1] }
  # fall back to the only / newest serial port
  $p = [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object | Select-Object -Last 1
  return $p
}

function Get-ScreenJpeg([int]$maxW, [int]$quality, [bool]$all) {
  $vs = [System.Windows.Forms.SystemInformation]::VirtualScreen
  $b  = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
  if ($all) { $x = $vs.X; $y = $vs.Y; $w = $vs.Width; $h = $vs.Height } else { $x = $b.X; $y = $b.Y; $w = $b.Width; $h = $b.Height }
  $full = New-Object System.Drawing.Bitmap $w, $h
  $g = [System.Drawing.Graphics]::FromImage($full)
  $g.CopyFromScreen($x, $y, 0, 0, (New-Object System.Drawing.Size $w, $h))
  $g.Dispose()
  # draw the cursor so Gene can see where the pointer is
  try {
    $ci = New-Object System.Windows.Forms.Cursor ([System.Windows.Forms.Cursor]::Current.Handle)
    $pos = [System.Windows.Forms.Cursor]::Position
    $g2 = [System.Drawing.Graphics]::FromImage($full)
    [System.Windows.Forms.Cursors]::Default.Draw($g2, (New-Object System.Drawing.Rectangle (($pos.X - $x), ($pos.Y - $y), 32, 32)))
    $g2.Dispose()
  } catch {}
  # scale down so the image is small and fast and the vision model reads it well
  $scale = 1.0; if ($maxW -gt 0 -and $w -gt $maxW) { $scale = $maxW / $w }
  $nw = [int]($w * $scale); $nh = [int]($h * $scale)
  $img = New-Object System.Drawing.Bitmap $nw, $nh
  $g3 = [System.Drawing.Graphics]::FromImage($img)
  $g3.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
  $g3.DrawImage($full, 0, 0, $nw, $nh); $g3.Dispose(); $full.Dispose()
  $ms = New-Object System.IO.MemoryStream
  $enc = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq 'image/jpeg' }
  $ep = New-Object System.Drawing.Imaging.EncoderParameters 1
  $ep.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter ([System.Drawing.Imaging.Encoder]::Quality, [long]$quality)
  $img.Save($ms, $enc, $ep); $img.Dispose()
  return @{ bytes = $ms.ToArray(); w = $nw; h = $nh }
}

if (-not $Port) { $Port = Find-GenePort }
if (-not $Port) { exit 1 }

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud
$sp.ReadTimeout = 2000; $sp.NewLine = "`n"
try { $sp.Open() } catch { exit 1 }
$sp.DtrEnable = $true   # some stacks need DTR before they will send
Start-Sleep -Milliseconds 200

while ($sp.IsOpen) {
  $line = $null
  try { $line = $sp.ReadLine() } catch { continue }
  if (-not $line) { continue }
  $line = $line.Trim()
  if (-not $line.StartsWith("@@")) { continue }            # Gene's own logs: ignore
  $t = $line.Substring(2).Split(" ", [System.StringSplitOptions]::RemoveEmptyEntries)
  $cmd = $t[0].ToUpper()
  if ($cmd -eq "BYE") { break }
  elseif ($cmd -eq "PING") {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $sp.Write("@@PONG $($b.Width)x$($b.Height)`n")
  }
  elseif ($cmd -eq "SHOT" -or $cmd -eq "SHOTALL") {
    $maxW = if ($t.Count -gt 1) { [int]$t[1] } else { 1280 }
    $q    = if ($t.Count -gt 2) { [int]$t[2] } else { 55 }
    try {
      $r = Get-ScreenJpeg $maxW $q ($cmd -eq "SHOTALL")
      $sp.Write("@@IMG $($r.bytes.Length) $($r.w) $($r.h)`n")
      $sp.BaseStream.Write($r.bytes, 0, $r.bytes.Length)
      $sp.BaseStream.Flush()
    } catch {
      $sp.Write("@@ERR $($_.Exception.Message -replace '[\r\n]',' ')`n")
    }
  }
}
$sp.Close()
