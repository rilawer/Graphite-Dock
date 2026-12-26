# Graphite Dock source uploader
# Run from the extracted Graphite-Dock source folder (or place this script there).
$ErrorActionPreference = 'Stop'
$repo = 'https://github.com/rilawer/Graphite-Dock.git'
$source = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not (Test-Path (Join-Path $source 'windows\src\main.cpp'))) {
    throw 'Place PUBLISH-GITHUB.ps1 inside the extracted Graphite-Dock folder, next to BUILD.cmd, then run it.'
}
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    throw 'Git for Windows is not installed or is not in PATH: https://git-scm.com/download/win'
}
$destination = Join-Path $env:TEMP ('GraphiteDock-Publish-' + [guid]::NewGuid().ToString('N'))
Write-Host "Cloning $repo ..." -ForegroundColor Cyan
& git clone $repo $destination
if ($LASTEXITCODE -ne 0) { throw 'git clone failed' }
Write-Host 'Copying complete source tree...' -ForegroundColor Cyan
$items = Get-ChildItem -LiteralPath $source -Force | Where-Object { $_.Name -notin @('.git', 'build-windows', 'build-tests') }
foreach ($item in $items) {
    Copy-Item -LiteralPath $item.FullName -Destination $destination -Recurse -Force
}
Push-Location $destination
try {
    & git add -A
    if ($LASTEXITCODE -ne 0) { throw 'git add failed' }
    & git diff --cached --stat
    & git commit -m 'Publish Graphite Dock 0.29.2 source'
    if ($LASTEXITCODE -ne 0) { throw 'git commit failed (configure git user.name and user.email if needed)' }
    & git push origin main
    if ($LASTEXITCODE -ne 0) { throw 'git push failed; authenticate using Git Credential Manager and retry' }
    Write-Host 'Graphite Dock source uploaded successfully!' -ForegroundColor Green
    Write-Host 'https://github.com/rilawer/Graphite-Dock'
} finally {
    Pop-Location
    Write-Host "Temporary working clone: $destination"
}
