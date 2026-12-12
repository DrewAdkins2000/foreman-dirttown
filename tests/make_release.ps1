# Builds a release folder and zip for one version: tests\make_release.ps1 -Version 1.2.0 [-Out <folder>]
param([Parameter(Mandatory = $true)][string]$Version, [string]$Out = "C:\Users\drewa\AppData\Local\Temp\claude\s\432178577476\scratchpad\releases")
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
$parts = $Version.Split('.'); $comma = "$($parts[0]),$($parts[1]),$($parts[2]),0"
foreach ($f in 'src\app\app.rc', 'src\loader\version.rc', 'src\mod\version.rc', 'src\setup\setup.rc') {
    $t = Get-Content $f -Raw
    $t = $t -replace '\d+,\d+,\d+,0', $comma -replace '"\d+\.\d+\.\d+"', "`"$Version`""
    Set-Content $f $t -NoNewline -Encoding utf8
}
foreach ($f in 'src\core\util.h', 'src\loader\fm_internal.h') { $t = Get-Content $f -Raw; Set-Content $f ($t -replace 'kVersion = "\d+\.\d+\.\d+"', "kVersion = `"$Version`"") -NoNewline -Encoding utf8 }
$t = Get-Content 'src\setup\setup_main.cpp' -Raw; Set-Content 'src\setup\setup_main.cpp' ($t -replace 'kBundledLoaderFallback = "\d+\.\d+\.\d+"', "kBundledLoaderFallback = `"$Version`"") -NoNewline -Encoding utf8
$t = Get-Content 'package\mod_manager\mod.toml' -Raw; Set-Content 'package\mod_manager\mod.toml' ($t -replace '(?m)^version = "\d+\.\d+\.\d+"', "version = `"$Version`"") -NoNewline -Encoding utf8
foreach ($f in 'package\mod_manager\README.txt', 'package\foreman\README.txt') { $t = Get-Content $f -Raw; Set-Content $f ($t -replace '(MANAGER|LOADER) \d+\.\d+\.\d+', "`$1 $Version") -NoNewline -Encoding utf8 }
$env:SKIP_SETUP = "1"; cmd /c ".\build.bat" | Out-Null; $ok1 = $LASTEXITCODE; Remove-Item Env:SKIP_SETUP
$env:LOOSE = "1"; cmd /c ".\build_setup.bat build\payload dist\loose\ForemanSetup.exe" | Out-Null; $ok2 = $LASTEXITCODE; Remove-Item Env:LOOSE
if ($ok1 -or $ok2) { throw "build failed ($ok1 $ok2)" }
$top = Join-Path $Out "Foreman $Version"; if (Test-Path $top) { Remove-Item $top -Recurse -Force }
New-Item -ItemType Directory "$top\Foreman files" -Force | Out-Null
Copy-Item .\dist\loose\ForemanSetup.exe $top
Copy-Item .\build\payload\game, .\build\payload\app "$top\Foreman files\" -Recurse
@"
FOREMAN - DIRT TOWN MOD MANAGER $Version

1. Keep this folder together: ForemanSetup.exe reads its files from the "Foreman files" folder beside it.
2. Run ForemanSetup.exe. It finds Dirt Town by itself (or pick the folder). No administrator rights needed.
3. Start Dirt Town: Foreman is on the main menu. F10 in a site opens the spawner.

Your installed mods keep working. Foreman keeps itself up to date (Settings > Foreman itself).
To remove Foreman: Windows Settings > Apps > Foreman.
"@ | Set-Content "$top\READ ME FIRST.txt" -Encoding ascii
$zip = Join-Path $Out "Foreman-$Version.zip"; Compress-Archive -Path $top -DestinationPath $zip -Force
[pscustomobject]@{ version = $Version; zip = $zip; sha256 = (Get-FileHash $zip).Hash.ToLower(); size = (Get-Item $zip).Length } | ConvertTo-Json
