# Sets the Dirt Town Trainer's menu key to ` (the key left of 1; Windows key code 192) instead of Insert.
# The trainer saves its settings when the game closes, so this waits for the game to exit first.
$ini = Join-Path $env:LOCALAPPDATA 'DirtTownTrainer\settings.ini'
if (Get-Process dirttown -ErrorAction SilentlyContinue) {
    Write-Host 'Waiting for Dirt Town to close (close the game now)...'
    while (Get-Process dirttown -ErrorAction SilentlyContinue) { Start-Sleep -Seconds 1 }
    Start-Sleep -Seconds 2
}
$lines = @()
if (Test-Path -LiteralPath $ini) { $lines = Get-Content -LiteralPath $ini | Where-Object { $_ -notmatch '^\s*key\.menu\s*=' } }
$lines += 'key.menu = 192'
Set-Content -LiteralPath $ini -Value $lines -Encoding ascii
Write-Host 'Done: the trainer menu key is now ` (left of 1). Start Dirt Town and press it.'
Select-String -LiteralPath $ini -Pattern '^key\.menu'
