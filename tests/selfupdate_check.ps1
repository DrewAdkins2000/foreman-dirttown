# After the self-update test: versions, the installer's log, kept settings; stops the test server.
$R = 'C:\Users\drewa\AppData\Local\Temp\claude\s\432178577476\scratchpad\releases'
$reg = Get-ItemProperty 'HKCU:\Software\DirtTownModManager'
$app = $reg.InstallDir; $game = $reg.GameDir
"registry version: $($reg.Version)"
"app:    " + (Get-Item "$app\DirtTownModManager.exe").VersionInfo.ProductVersion
"loader: " + (Get-Item "$game\version.dll").VersionInfo.ProductVersion
"in-game manager: " + (Get-Item "$game\mods\mod_manager\dt_modmanager.dll").VersionInfo.ProductVersion
"uninstall entry: " + (Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\DirtTownModManager').DisplayVersion
"running: " + ((Get-Process DirtTownModManager -ErrorAction SilentlyContinue | ForEach-Object { $_.Path }) -join ', ')
"--- update log"
Get-Content "$env:LOCALAPPDATA\DirtTownModManager\update\setup.log" -Tail 12
"--- settings kept"
$s = Get-Content "$env:LOCALAPPDATA\DirtTownModManager\settings.json" -Raw | ConvertFrom-Json
"shareUsage=$($s.shareUsage) updateForeman=$($s.updateForeman) launched=$($s.foremanUpdateLaunched) uiScale=$($s.uiScale)"
"--- manager.log self-update lines"
Select-String -Path "$env:LOCALAPPDATA\DirtTownModManager\manager.log" -Pattern 'self-update' | Select-Object -Last 6 | ForEach-Object { $_.Line }
$pidFile = "$R\server.pid"; if (Test-Path $pidFile) { Stop-Process -Id (Get-Content $pidFile) -ErrorAction SilentlyContinue; Remove-Item $pidFile; "test server stopped" }
