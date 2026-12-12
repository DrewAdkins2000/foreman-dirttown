$out = Join-Path $PSScriptRoot 'real_uninstall_result.txt'
$un = "$env:LOCALAPPDATA\Programs\Dirt Town Mod Manager\Uninstall Foreman.exe"
$p = Start-Process -FilePath $un -ArgumentList @('--uninstall', '--silent', '--remove-loader', '--remove-cache', '--log', "`"$PSScriptRoot\real_uninstall.log`"") -Wait -PassThru
"EXIT CODE: $($p.ExitCode)" | Set-Content $out
Start-Sleep 6
$G = 'C:\Program Files (x86)\Steam\steamapps\common\Dirt Town'
"--- game folder: " + ((Get-ChildItem $G -Force | ForEach-Object Name) -join ', ') | Add-Content $out
"--- mods: " + ((Get-ChildItem "$G\mods" -Force | ForEach-Object Name) -join ', ') | Add-Content $out
"--- app folder exists: " + (Test-Path "$env:LOCALAPPDATA\Programs\Dirt Town Mod Manager") | Add-Content $out
"--- settings/cache exists: " + (Test-Path "$env:LOCALAPPDATA\DirtTownModManager") | Add-Content $out
"--- uninstall key: " + [bool](Get-Item 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\DirtTownModManager' -ErrorAction SilentlyContinue) | Add-Content $out
"--- our key: " + [bool](Get-Item 'HKCU:\Software\DirtTownModManager' -ErrorAction SilentlyContinue) | Add-Content $out
"--- nxm: " + (Get-ItemProperty 'HKCU:\Software\Classes\nxm\shell\open\command' -ErrorAction SilentlyContinue).'(default)' | Add-Content $out
"--- start menu: " + ((Get-ChildItem "$env:APPDATA\Microsoft\Windows\Start Menu\Programs" -Filter '*Mod Manager*' | ForEach-Object Name) -join ', ') | Add-Content $out
Get-Content "$PSScriptRoot\real_uninstall.log" -Tail 25 | Add-Content $out
"written $out"
