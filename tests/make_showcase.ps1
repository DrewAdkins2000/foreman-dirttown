# The showcase game folder for the Nexus screenshots: a copy of real mods (from the backups), Foreman, a load log and
# Nexus links. Never the real game folder.
$root = Split-Path $PSScriptRoot -Parent
$G = 'C:\Program Files (x86)\Steam\steamapps\common\Dirt Town'; $B = "$G\_mods_backup_2026-12-10"; $S = 'C:\Users\drewa\AppData\Local\Temp\claude\s\432178577476\scratchpad\sc\game'; $M = "$S\mods"
if (Test-Path $S) { & (Join-Path $PSScriptRoot "remove_long.ps1") -Path $S | Out-Null }
New-Item -ItemType Directory "$M", "$S\mod_configs" -Force | Out-Null
New-Item -ItemType File "$S\dirttown.exe" | Out-Null
foreach ($mod in 'autopilot','cat335f','cedar_creek','heavyworks','trainer') { Copy-Item "$B\from_2026-12-11_evening\mods\$mod" "$M\$mod" -Recurse }
foreach ($mod in 'd6xe','heavy_haul','kenworth_w900','ht75_water_tank','pelle_335f','paving_native') { if (Test-Path "$B\mods\$mod") { Copy-Item "$B\mods\$mod" "$M\$mod" -Recurse -ErrorAction SilentlyContinue } }
Copy-Item "$B\mods\machine_intelligence" "$M\_machine_intelligence" -Recurse -ErrorAction SilentlyContinue
Copy-Item "$B\from_2026-12-11_evening\mod_configs\*" "$S\mod_configs\" -ErrorAction SilentlyContinue; Copy-Item "$B\mod_configs\*" "$S\mod_configs\" -ErrorAction SilentlyContinue
Copy-Item "$root\build\payload\game\version.dll" "$S\version.dll"; New-Item -ItemType Directory "$M\foreman", "$M\mod_manager" -Force | Out-Null
Copy-Item "$root\build\payload\game\mods\foreman\*" "$M\foreman\"; Copy-Item "$root\build\payload\game\mods\mod_manager\*" "$M\mod_manager\"
Copy-Item "$root\showcase\foreman.log" "$M\foreman.log"
$now = [int][double]::Parse((Get-Date -UFormat %s)); $old = $now - 9*86400
function L($id, $fid, $v, $fn, $mn, $at, $fd) { [ordered]@{ modId = $id; fileId = $fid; version = $v; fileName = $fn; modName = $mn; installedAt = $at; fileDate = $fd; autoUpdate = $true } }
$links = [ordered]@{ format = 1; mods = [ordered]@{
  autopilot = (L 104 285 '0.4.0' 'AutoDump' 'AutoDump Automatic Driving' $old 1796831833)
  cat335f = (L 110 400 '2.1.1' 'Cat 335F' 'Cat 335F' ($now-3600) ($now-4000))
  heavyworks = (L 139 401 '1.8.3' 'HeavyWorks' 'HeavyWorks' ($now-3500) ($now-4000))
  trainer = (L 66 402 '1.5.4' 'Dirt Town Trainer' 'Dirt Town Trainer - In-Game Mod Menu' ($now-7200) ($now-8000))
  kenworth_w900 = (L 63 406 '1' 'Kenworth W900A' 'Kenworth W900A Hooklift' $old ($now-60))
  paving_native = (L 92 407 '1.1' 'Paving' 'Paving - Pour Your Own Asphalt Roads' $old ($now-60))
} }
New-Item -ItemType Directory "$M\.manager" -Force | Out-Null
$links | ConvertTo-Json -Depth 5 | Set-Content "$M\.manager\installed.json" -Encoding utf8
[ordered]@{ profiles = [ordered]@{ 'Public branch' = @('autopilot','cat335f','cedar_creek','heavyworks','trainer'); 'Staging tests' = @('autopilot','d6xe') } } | ConvertTo-Json -Depth 4 | Set-Content "$M\.manager\profiles.json" -Encoding utf8
(Get-Item "$M\foreman.log").LastWriteTime = (Get-Date).AddMinutes(2)   # the last game start came after the mods were installed
"showcase ready: $S"
