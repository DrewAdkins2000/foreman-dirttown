# Puts a release build over the installed Foreman in update mode (as the self-updater does) and compares the files.
param([string]$Version = '1.2.1')
$rel = "C:\Users\drewa\AppData\Local\Temp\claude\s\432178577476\scratchpad\releases\Foreman $Version"
Get-Process DirtTownModManager -ErrorAction SilentlyContinue | ForEach-Object { $_.CloseMainWindow() | Out-Null }
Start-Sleep 3
$p = Start-Process "$rel\ForemanSetup.exe" -ArgumentList '--update --relaunch' -Wait -PassThru
"installer exit $($p.ExitCode)"
$reg = Get-ItemProperty 'HKCU:\Software\DirtTownModManager'
$pairs = @(
    @("$($reg.InstallDir)\DirtTownModManager.exe", "$rel\Foreman files\app\DirtTownModManager.exe"),
    @("$($reg.GameDir)\version.dll", "$rel\Foreman files\game\version.dll"),
    @("$($reg.GameDir)\mods\mod_manager\dt_modmanager.dll", "$rel\Foreman files\game\mods\mod_manager\dt_modmanager.dll"))
foreach ($pr in $pairs) { "{0}: {1}" -f (Split-Path $pr[0] -Leaf), $(if ((Get-FileHash $pr[0]).Hash -eq (Get-FileHash $pr[1]).Hash) { 'same as the release' } else { 'DIFFERENT' }) }
