$out = Join-Path $PSScriptRoot 'real_logs.txt'
"== manager.log" | Set-Content $out
Get-Content "$env:LOCALAPPDATA\DirtTownModManager\manager.log" -Tail 30 -ErrorAction SilentlyContinue | Add-Content $out
"== settings.json has a key: " + [bool]((Get-Content "$env:LOCALAPPDATA\DirtTownModManager\settings.json" -Raw -ErrorAction SilentlyContinue) -match '"apiKey": "[A-Za-z0-9+/=]{20,}"') | Add-Content $out
"== nxm handler: " + (Get-ItemProperty 'HKCU:\Software\Classes\nxm\shell\open\command' -ErrorAction SilentlyContinue).'(default)' | Add-Content $out
"== newest Downloads" | Add-Content $out
$dl = (New-Object -ComObject Shell.Application).NameSpace('shell:Downloads').Self.Path
Get-ChildItem $dl -File -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 4 | ForEach-Object { "{0} | {1}" -f $_.Name, $_.LastWriteTime } | Add-Content $out
"written $out"
