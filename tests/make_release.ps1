# Builds the release zip for one version: tests\make_release.ps1 -Version 3.0.1
# Sets the version everywhere, runs build.bat, and prints what goes into
# finepointinteractive.com/projects/dirttown/foreman/mod/latest.json (version, url, sha256).
param([Parameter(Mandatory = $true)][string]$Version)
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
$parts = $Version.Split('.'); $comma = "$($parts[0]),$($parts[1]),$($parts[2]),0"
foreach ($f in 'src\loader\version.rc', 'src\mod\version.rc') {
    $t = Get-Content $f -Raw
    $t = $t -replace '\d+,\d+,\d+,0', $comma -replace '"\d+\.\d+\.\d+"', "`"$Version`""
    Set-Content $f $t -NoNewline -Encoding utf8
}
foreach ($f in 'src\core\util.h', 'src\loader\fm_internal.h') { $t = Get-Content $f -Raw; Set-Content $f ($t -replace 'kVersion = "\d+\.\d+\.\d+"', "kVersion = `"$Version`"") -NoNewline -Encoding utf8 }
$t = Get-Content 'package\mod_manager\mod.toml' -Raw; Set-Content 'package\mod_manager\mod.toml' ($t -replace '(?m)^version = "\d+\.\d+\.\d+"', "version = `"$Version`"") -NoNewline -Encoding utf8
foreach ($f in 'package\mod_manager\README.txt', 'package\foreman\README.txt', 'package\Foreman - README.txt') { $t = Get-Content $f -Raw; Set-Content $f ($t -replace '(MANAGER|LOADER) \d+\.\d+\.\d+', "`$1 $Version") -NoNewline -Encoding utf8 }
cmd /c ".\build.bat" | Out-Null
if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" }
$zip = Join-Path $root "dist\Foreman-$Version.zip"
[pscustomobject]@{ version = $Version; url = "https://finepointinteractive.com/projects/dirttown/foreman/mod/Foreman-$Version.zip"; sha256 = (Get-FileHash $zip).Hash.ToLower(); zip = $zip; size = (Get-Item $zip).Length } | ConvertTo-Json
