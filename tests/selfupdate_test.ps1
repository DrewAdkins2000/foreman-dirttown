# Self-update test on this PC: installs Foreman 1.2.0, serves a 1.2.1 test update from 127.0.0.1:8899 and opens
# Foreman pointed at it (FOREMAN_UPDATE_URL). Nothing public is involved.
$R = 'C:\Users\drewa\AppData\Local\Temp\claude\s\432178577476\scratchpad\releases'
if (Get-Process dirttown -ErrorAction SilentlyContinue) { Write-Host 'Close Dirt Town first, then run this again.'; return }
Get-Process DirtTownModManager -ErrorAction SilentlyContinue | ForEach-Object { $_.CloseMainWindow() | Out-Null }
Start-Sleep 2
Write-Host 'Installing Foreman 1.2.0 ...'
$p = Start-Process "$R\Foreman 1.2.0\ForemanSetup.exe" -ArgumentList "--silent --log `"$R\install-1.2.0.log`"" -Wait -PassThru
Write-Host "  installer exit code $($p.ExitCode)"
$app = (Get-ItemProperty 'HKCU:\Software\DirtTownModManager').InstallDir
Write-Host "  installed in $app : $((Get-Item "$app\DirtTownModManager.exe").VersionInfo.ProductVersion)"
Write-Host 'Starting the test update server on 127.0.0.1:8899 ...'
$srv = Start-Process python -ArgumentList "-m http.server 8899 --bind 127.0.0.1 --directory `"$R`"" -WindowStyle Hidden -PassThru
Set-Content "$R\server.pid" $srv.Id
Start-Sleep 2
Write-Host 'Opening Foreman 1.2.0 pointed at the test update ...'
$env:FOREMAN_UPDATE_URL = 'http://127.0.0.1:8899/latest.json'
Start-Process "$app\DirtTownModManager.exe" -ArgumentList '--tab 4'
Write-Host ''
Write-Host 'In Foreman: Settings > FOREMAN ITSELF > CHECK FOR A NEW VERSION, then INSTALL NOW.'
Write-Host 'Foreman closes, updates to 1.2.1 and opens again with "Foreman updated to 1.2.1".'
