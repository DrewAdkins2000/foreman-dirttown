# Puts the newly built Foreman (loader + in-game manager) into the game folder once Dirt Town is closed.
$root = Split-Path $PSScriptRoot -Parent
$G = 'C:\Program Files (x86)\Steam\steamapps\common\Dirt Town'
$P = Join-Path $root 'build\payload\game'
if (Get-Process dirttown -ErrorAction SilentlyContinue) {
    Write-Host 'Waiting for Dirt Town to close (close the game now)...'
    while (Get-Process dirttown -ErrorAction SilentlyContinue) { Start-Sleep -Seconds 1 }
    Start-Sleep -Seconds 2
}
Copy-Item "$P\version.dll" "$G\version.dll" -Force
Copy-Item "$P\mods\foreman\*" "$G\mods\foreman\" -Force
Copy-Item "$P\mods\mod_manager\*" "$G\mods\mod_manager\" -Force
Get-Item "$G\version.dll", "$G\mods\mod_manager\dt_modmanager.dll", "$G\mods\mod_manager\mod.toml" | Format-Table Name, LastWriteTime -AutoSize
Write-Host 'Done: start Dirt Town, load a site and press F10.'
