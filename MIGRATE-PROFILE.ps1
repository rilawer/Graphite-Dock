$ErrorActionPreference = 'Stop'
$source = Join-Path $env:LOCALAPPDATA 'PlankReloaded'
$target = Join-Path $env:LOCALAPPDATA 'GraphiteDock'
if (Get-Process -Name PlankReloaded,GraphiteDock -ErrorAction SilentlyContinue) { throw 'Exit both dock applications first.' }
if (!(Test-Path -LiteralPath $source -PathType Container)) { throw 'No compatible profile found.' }
if (Test-Path -LiteralPath $target) { throw 'Destination already exists. Back it up and move it aside before migration.' }
$stage = "$target.migration-$([Guid]::NewGuid().ToString('N'))"
Copy-Item -LiteralPath $source -Destination $stage -Recurse
Get-ChildItem -LiteralPath $stage -Recurse -File -Filter '*.plankstyle' | ForEach-Object { Rename-Item -LiteralPath $_.FullName -NewName ($_.BaseName + '.graphitestyle') }
Move-Item -LiteralPath $stage -Destination $target
Write-Host 'Profile copied. Original profile retained. Enable startup in Graphite Dock if desired.'
