param([string]$Args2 = "", [string]$Out = "shot.png", [int]$Wait = 8)
$exe = Join-Path $PSScriptRoot "..\build\out\DirtTownModManager.exe"
Get-Process DirtTownModManager -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300
$p = if ($Args2) { Start-Process -FilePath $exe -ArgumentList $Args2 -PassThru } else { Start-Process -FilePath $exe -PassThru }
Start-Sleep -Seconds $Wait
$p.Refresh()
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W2 { [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r); [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
public struct RECT { public int L,T,R,B; } }
"@
Add-Type -AssemblyName System.Drawing
[W2]::SetForegroundWindow($p.MainWindowHandle) | Out-Null; Start-Sleep -Milliseconds 700
$r = New-Object W2+RECT; [W2]::GetWindowRect($p.MainWindowHandle, [ref]$r) | Out-Null
$bmp = New-Object System.Drawing.Bitmap ($r.R-$r.L), ($r.B-$r.T); $g = [System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size)
$bmp.Save((Join-Path $PSScriptRoot $Out)); "alive=$(-not $p.HasExited) saved $Out"
