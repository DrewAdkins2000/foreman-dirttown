# Captures the desktop app's window contents (client area only) at 1920x1080 for the Nexus gallery.
#   .\tests\capture.ps1 -AppArgs '--tab 1 --select-mod autopilot' -Out installed.png [-Wait 8] [-Keep]
param([string]$AppArgs = "", [string]$Out = "shot.png", [int]$Wait = 8, [switch]$Keep, [string]$Telemetry = "http://127.0.0.1:9")
$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root "build\out\DirtTownModManager.exe"
$game = 'C:\Users\drewa\AppData\Local\Temp\claude\s\432178577476\scratchpad\sc\game'
$outDir = Join-Path $root "showcase\raw"
New-Item -ItemType Directory $outDir -Force | Out-Null
Get-Process DirtTownModManager -ErrorAction SilentlyContinue | Stop-Process -Force
& (Join-Path $PSScriptRoot "make_showcase.ps1") | Out-Null
Start-Sleep -Milliseconds 400
$env:DTMM_TELEMETRY_URL = $Telemetry      # the showcase never reports to the live panel (default: an address that goes nowhere)
$argList = "--game-dir `"$game`" $AppArgs"
$p = Start-Process -FilePath $exe -ArgumentList $argList -PassThru -WindowStyle Minimized
Remove-Item Env:DTMM_TELEMETRY_URL
Add-Type @"
using System; using System.Runtime.InteropServices;
public class Cap {
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  public struct R { public int L, T, Rt, B; }
}
"@
[Cap]::SetThreadDpiAwarenessContext([IntPtr](-4)) | Out-Null   # per-monitor v2: real pixels
Add-Type -AssemblyName System.Drawing
for ($i = 0; $i -lt 40 -and $p.MainWindowHandle -eq 0; $i++) { Start-Sleep -Milliseconds 250; $p.Refresh() }
$h = $p.MainWindowHandle
[Cap]::ShowWindow($h, 4) | Out-Null   # SW_SHOWNOACTIVATE (it started minimized)
# off-screen and not activated: nothing on the user's screen, nothing they can click by accident.
# Size the outer frame so the client area is exactly 1920x1080 (measured after it is restored; twice, as the frame can change).
$wr = New-Object Cap+R; $cr = New-Object Cap+R
for ($k = 0; $k -lt 3; $k++) {
  [Cap]::GetWindowRect($h, [ref]$wr) | Out-Null; [Cap]::GetClientRect($h, [ref]$cr) | Out-Null
  $bw = ($wr.Rt - $wr.L) - ($cr.Rt - $cr.L); $bh = ($wr.B - $wr.T) - ($cr.B - $cr.T)
  [Cap]::SetWindowPos($h, [IntPtr]::Zero, -4000, 60, 1920 + $bw, 1080 + $bh, 0x0054) | Out-Null
  Start-Sleep -Milliseconds 300
}
Start-Sleep -Seconds $Wait
[Cap]::GetClientRect($h, [ref]$cr) | Out-Null
$bmp = New-Object System.Drawing.Bitmap ($cr.Rt), ($cr.B)
$g = [System.Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
[Cap]::PrintWindow($h, $dc, 3) | Out-Null          # PW_CLIENTONLY | PW_RENDERFULLCONTENT
$g.ReleaseHdc($dc); $g.Dispose()
$path = Join-Path $outDir $Out
$bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
"saved $path ($($cr.Rt)x$($cr.B))"
if (-not $Keep) { Stop-Process -Id $p.Id -Force }
