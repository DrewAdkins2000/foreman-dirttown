# Deletes a folder that has paths longer than 260 characters (uses the \\?\ prefix). Refuses anything short or empty.
param([Parameter(Mandatory = $true)][string]$Path)
$full = [System.IO.Path]::GetFullPath($Path)
if ($full.Length -lt 20 -or -not ($full -match '\\(showcase|sc)\\game$')) { throw "refusing to delete '$full'" }
if (Test-Path -LiteralPath $full) { [System.IO.Directory]::Delete("\\?\$full", $true) }
"removed: $full -> " + (-not (Test-Path -LiteralPath $full))
