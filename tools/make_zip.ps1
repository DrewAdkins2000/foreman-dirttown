# Zips build\payload (Foreman laid out like the game folder) into dist\Foreman-<version>.zip. build.bat runs it.
$root = Split-Path $PSScriptRoot -Parent
$m = Select-String -Path (Join-Path $root 'src\core\util.h') -Pattern 'kVersion = "([^"]+)"'
if (-not $m) { throw 'kVersion not found in src\core\util.h' }
$v = $m.Matches[0].Groups[1].Value
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory $dist -Force | Out-Null
$zip = Join-Path $dist "Foreman-$v.zip"
Compress-Archive -Path (Join-Path $root 'build\payload\*') -DestinationPath $zip -Force
Write-Host ''
Write-Host "Build OK: $zip"
Write-Host "sha256 $((Get-FileHash $zip -Algorithm SHA256).Hash.ToLower())"
