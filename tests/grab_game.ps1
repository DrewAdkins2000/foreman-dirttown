# Saves the game window (only that window) to a PNG with PrintWindow(PW_RENDERFULLCONTENT).
param([string]$Out)
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class GG {
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  public struct R { public int L, T, Rt, B; }
}
"@
[GG]::SetThreadDpiAwarenessContext([IntPtr](-4)) | Out-Null
$h = (Get-Process dirttown).MainWindowHandle
$r = New-Object GG+R; [GG]::GetClientRect($h, [ref]$r) | Out-Null
$bmp = New-Object System.Drawing.Bitmap ($r.Rt - $r.L), ($r.B - $r.T)
$g = [System.Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
[GG]::PrintWindow($h, $dc, 3) | Out-Null; $g.ReleaseHdc($dc); $g.Dispose()
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png); "saved $Out $($bmp.Width)x$($bmp.Height)"
