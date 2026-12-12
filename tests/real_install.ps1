$root = Split-Path $PSScriptRoot -Parent
$game = 'C:\Program Files (x86)\Steam\steamapps\common\Dirt Town'
$p = Start-Process -FilePath (Join-Path $root 'dist\DirtTownModManagerSetup.exe') -ArgumentList @('--silent', '--game', "`"$game`"", '--log', "`"$PSScriptRoot\real_install.log`"") -Wait -PassThru
"EXIT CODE: $($p.ExitCode)" | Tee-Object -FilePath "$PSScriptRoot\real_install_result.txt"
Get-Content "$PSScriptRoot\real_install.log" -Tail 40 | Tee-Object -FilePath "$PSScriptRoot\real_install_result.txt" -Append
"--- nxm: " + (Get-ItemProperty 'HKCU:\Software\Classes\nxm\shell\open\command' -ErrorAction SilentlyContinue).'(default)' | Tee-Object -FilePath "$PSScriptRoot\real_install_result.txt" -Append
"--- uninstall key: " + (Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\DirtTownModManager' -ErrorAction SilentlyContinue).DisplayName | Tee-Object -FilePath "$PSScriptRoot\real_install_result.txt" -Append
"--- app dir: " + ((Get-ChildItem "$env:LOCALAPPDATA\Programs\Dirt Town Mod Manager" -ErrorAction SilentlyContinue | ForEach-Object Name) -join ', ') | Tee-Object -FilePath "$PSScriptRoot\real_install_result.txt" -Append
"--- game mods: " + ((Get-ChildItem "$game\mods" -Force | ForEach-Object Name) -join ', ') | Tee-Object -FilePath "$PSScriptRoot\real_install_result.txt" -Append
"--- version.dll: " + (Get-Item "$game\version.dll" -ErrorAction SilentlyContinue).VersionInfo.ProductVersion | Tee-Object -FilePath "$PSScriptRoot\real_install_result.txt" -Append
