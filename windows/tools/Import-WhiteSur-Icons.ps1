[CmdletBinding()]
param(
    [string]$ThemeDirectory = (Join-Path $env:LOCALAPPDATA 'GraphiteDock\icon-themes\WhiteSur'),
    [string]$BrowserPath = ''
)

$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

function Find-WhiteSurBrowser {
    param([string]$RequestedPath)
    if (-not [string]::IsNullOrWhiteSpace($RequestedPath) -and (Test-Path -LiteralPath $RequestedPath -PathType Leaf)) {
        return (Resolve-Path -LiteralPath $RequestedPath).Path
    }

    $candidates = @(
        (Join-Path $env:ProgramFiles 'Microsoft\Edge\Application\msedge.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'),
        (Join-Path $env:LOCALAPPDATA 'Microsoft\Edge\Application\msedge.exe'),
        (Join-Path $env:ProgramFiles 'Google\Chrome\Application\chrome.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Google\Chrome\Application\chrome.exe'),
        (Join-Path $env:LOCALAPPDATA 'Google\Chrome\Application\chrome.exe')
    )

    foreach ($candidate in $candidates) {
        if (-not [string]::IsNullOrWhiteSpace($candidate) -and (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            return $candidate
        }
    }

    $command = Get-Command msedge.exe, chrome.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { return $command.Source }
    throw 'Не найден Microsoft Edge или Google Chrome. Установи один из этих браузеров либо передай путь через -BrowserPath.'
}

function Convert-WhiteSurSvgToPng {
    param(
        [string]$Browser,
        [string]$SvgPath,
        [string]$PngPath,
        [string]$WorkDirectory
    )

    $svgBytes = [System.IO.File]::ReadAllBytes($SvgPath)
    $svgBase64 = [Convert]::ToBase64String($svgBytes)
    $htmlPath = Join-Path $WorkDirectory 'render-icon.html'
    $profilePath = Join-Path $WorkDirectory 'edge-profile'
    New-Item -ItemType Directory -Force -Path $profilePath | Out-Null

    $html = @"
<!doctype html>
<html><head><meta charset="utf-8"><style>
html,body{margin:0;padding:0;width:512px;height:512px;overflow:hidden;background:transparent}
body{display:flex;align-items:center;justify-content:center}
img{display:block;width:512px;height:512px;object-fit:contain;background:transparent}
</style></head><body><img alt="WhiteSur icon" src="data:image/svg+xml;base64,$svgBase64"></body></html>
"@
    [System.IO.File]::WriteAllText($htmlPath, $html, [System.Text.UTF8Encoding]::new($false))

    if (Test-Path -LiteralPath $PngPath) { Remove-Item -LiteralPath $PngPath -Force }
    $htmlUri = ([System.Uri]$htmlPath).AbsoluteUri
    $quotedProfile = '"' + $profilePath + '"'
    $quotedPng = '"' + $PngPath + '"'
    $arguments = @(
        '--headless=new',
        '--disable-gpu',
        '--disable-extensions',
        '--disable-background-networking',
        '--no-first-run',
        '--no-default-browser-check',
        '--default-background-color=00000000',
        '--hide-scrollbars',
        '--force-device-scale-factor=1',
        '--window-size=512,512',
        '--run-all-compositor-stages-before-draw',
        '--virtual-time-budget=1800',
        "--user-data-dir=$quotedProfile",
        "--screenshot=$quotedPng",
        "`"$htmlUri`""
    ) -join ' '

    $process = Start-Process -FilePath $Browser -ArgumentList $arguments -WindowStyle Hidden -PassThru
    if (-not $process.WaitForExit(30000)) {
        try { $process.Kill() } catch { }
        throw "Тайм-аут при преобразовании $([System.IO.Path]::GetFileName($SvgPath))."
    }
    if ($process.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $PngPath -PathType Leaf)) {
        throw "Браузер не смог преобразовать $([System.IO.Path]::GetFileName($SvgPath)) в PNG."
    }
    $pngInfo = Get-Item -LiteralPath $PngPath
    if ($pngInfo.Length -lt 1024) {
        throw "Получен пустой или неполный PNG для $([System.IO.Path]::GetFileName($SvgPath))."
    }
}

$downloadRoot = Join-Path $env:TEMP ('GraphiteDock-WhiteSur-' + [Guid]::NewGuid().ToString('N'))
$archivePath = Join-Path $downloadRoot 'whitesur-source.zip'
$extractPath = Join-Path $downloadRoot 'extract'
$sourceCopy = Join-Path $ThemeDirectory 'source\apps\scalable'
$iconOutput = Join-Path $ThemeDirectory 'icons'
$mappingPath = Join-Path $ThemeDirectory 'mappings.txt'

# WhiteSur upstream application artwork is distributed as SVG in src/apps/scalable.
# Map Windows process names to the matching upstream icon basenames.
$appMappings = @(
    @{ Exe = 'firefox.exe'; Names = @('firefox', 'firefox-icon', 'mozilla-firefox', 'org.mozilla.firefox', 'firefox-esr', 'firefox-devedition') },
    @{ Exe = 'telegram.exe'; Names = @('telegram', 'telegram-desktop', 'org.telegram.desktop') },
    @{ Exe = 'steam.exe'; Names = @('steam', 'com.valvesoftware.steam', 'steam_icon_10', 'steam_icon_100', 'steam_icon_20', 'steam_icon_240', 'steam_icon_440', 'steam_icon_730', 'steam_icon_1046930', 'steam_icon_1572920') },
    @{ Exe = 'discord.exe'; Names = @('discord', 'com.discordapp.Discord') },
    @{ Exe = 'obs64.exe'; Names = @('obs', 'obs-studio', 'com.obsproject.Studio') },
    @{ Exe = 'obs32.exe'; Names = @('obs', 'obs-studio', 'com.obsproject.Studio') },
    @{ Exe = 'code.exe'; Names = @('visual-studio-code', 'vscode', 'code', 'com.visualstudio.code') },
    @{ Exe = 'codium.exe'; Names = @('vscodium', 'com.vscodium.codium') },
    @{ Exe = 'windowsterminal.exe'; Names = @('terminal', 'utilities-terminal', 'org.gnome.Terminal', 'org.kde.konsole') },
    @{ Exe = 'wt.exe'; Names = @('terminal', 'utilities-terminal', 'org.gnome.Terminal', 'org.kde.konsole') },
    @{ Exe = 'cmd.exe'; Names = @('terminal', 'utilities-terminal', 'org.gnome.Terminal', 'org.kde.konsole') },
    @{ Exe = 'explorer.exe'; Names = @('file-manager', 'system-file-manager', 'org.gnome.Nautilus') },
    @{ Exe = 'chrome.exe'; Names = @('google-chrome', 'google-chrome-stable', 'chromium') },
    @{ Exe = 'msedge.exe'; Names = @('microsoft-edge', 'microsoft-edge-beta') },
    @{ Exe = 'brave.exe'; Names = @('brave', 'brave-browser') },
    @{ Exe = 'vivaldi.exe'; Names = @('vivaldi') },
    @{ Exe = 'spotify.exe'; Names = @('spotify-client', 'spotify') },
    @{ Exe = 'vlc.exe'; Names = @('vlc') }
)

try {
    Write-Host 'Поиск Edge / Chrome...' -ForegroundColor Cyan
    $browser = Find-WhiteSurBrowser -RequestedPath $BrowserPath
    Write-Host "Браузер: $browser" -ForegroundColor DarkGray

    New-Item -ItemType Directory -Force -Path $downloadRoot, $extractPath, $sourceCopy, $iconOutput | Out-Null
    $archiveUri = 'https://github.com/vinceliuice/WhiteSur-icon-theme/archive/refs/heads/master.zip'
    Write-Host 'Загрузка исходных иконок WhiteSur из официального репозитория...' -ForegroundColor Cyan
    $downloadSource = $archiveUri
    try {
        Invoke-WebRequest -Uri $archiveUri -OutFile $archivePath -UseBasicParsing
    }
    catch {
        Write-Host 'GitHub недоступен, пробую зеркало SourceForge...' -ForegroundColor Yellow
        $downloadSource = 'https://sourceforge.net/projects/whitesur-icon-theme.mirror/files/latest/download'
        Invoke-WebRequest -Uri $downloadSource -OutFile $archivePath -UseBasicParsing
    }
    Expand-Archive -LiteralPath $archivePath -DestinationPath $extractPath -Force

    $sourceRoot = Get-ChildItem -LiteralPath $extractPath -Directory | Where-Object {
        Test-Path -LiteralPath (Join-Path $_.FullName 'src\apps\scalable')
    } | Select-Object -First 1
    if (-not $sourceRoot) { throw 'В загруженном архиве не найдена папка src\apps\scalable.' }

    $svgRoot = Join-Path $sourceRoot.FullName 'src\apps\scalable'
    $svgFiles = @(Get-ChildItem -LiteralPath $svgRoot -Filter '*.svg' -File -Recurse)
    if ($svgFiles.Count -eq 0) { throw 'В WhiteSur-архиве не найдены SVG-значки приложений.' }

    $fileIndex = @{}
    foreach ($file in $svgFiles) {
        $key = $file.BaseName.ToLowerInvariant()
        if (-not $fileIndex.ContainsKey($key)) { $fileIndex[$key] = $file }
    }

    # Also inspect pinned desktop shortcuts and executable paths. If an app's
    # executable basename matches an upstream WhiteSur SVG, import it too.
    $mappingSpecs = New-Object System.Collections.Generic.List[object]
    $knownExecutables = @{}
    foreach ($mapping in $appMappings) {
        $mappingSpecs.Add($mapping)
        $knownExecutables[$mapping.Exe.ToLowerInvariant()] = $true
    }

    $pinnedAppsFile = Join-Path $env:LOCALAPPDATA 'GraphiteDock\config\apps.txt'
    if (Test-Path -LiteralPath $pinnedAppsFile -PathType Leaf) {
        $shortcutShell = $null
        try { $shortcutShell = New-Object -ComObject WScript.Shell } catch { }
        foreach ($rawEntry in Get-Content -LiteralPath $pinnedAppsFile -Encoding UTF8) {
            $entry = $rawEntry.Trim()
            if ([string]::IsNullOrWhiteSpace($entry) -or $entry.StartsWith('#') -or $entry.StartsWith('shell:', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
            $targetPath = $entry
            if ([System.IO.Path]::GetExtension($entry).Equals('.lnk', [System.StringComparison]::OrdinalIgnoreCase) -and $shortcutShell) {
                try {
                    $shortcut = $shortcutShell.CreateShortcut($entry)
                    if (-not [string]::IsNullOrWhiteSpace($shortcut.TargetPath)) { $targetPath = $shortcut.TargetPath }
                } catch { continue }
            }
            $exeName = [System.IO.Path]::GetFileName($targetPath)
            if ([string]::IsNullOrWhiteSpace($exeName) -or -not $exeName.EndsWith('.exe', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
            $exeKey = $exeName.ToLowerInvariant()
            if ($knownExecutables.ContainsKey($exeKey)) { continue }
            $stemKey = [System.IO.Path]::GetFileNameWithoutExtension($exeName).ToLowerInvariant()
            if ($fileIndex.ContainsKey($stemKey)) {
                $mappingSpecs.Add(@{ Exe = $exeName; Names = @($stemKey) })
                $knownExecutables[$exeKey] = $true
            }
        }
    }

    $generatedMappings = New-Object System.Collections.Generic.List[string]
    $convertedCount = 0
    foreach ($mapping in $mappingSpecs) {
        $sourceSvg = $null
        foreach ($candidateName in $mapping.Names) {
            $candidateKey = $candidateName.ToLowerInvariant()
            if ($fileIndex.ContainsKey($candidateKey)) {
                $sourceSvg = $fileIndex[$candidateKey]
                break
            }
        }

        if (-not $sourceSvg) {
            Write-Host "Не найдено в WhiteSur: $($mapping.Exe)" -ForegroundColor Yellow
            continue
        }

        $outputName = [System.IO.Path]::GetFileNameWithoutExtension($mapping.Exe)
        $pngPath = Join-Path $iconOutput ($outputName + '.png')
        try {
            Convert-WhiteSurSvgToPng -Browser $browser -SvgPath $sourceSvg.FullName -PngPath $pngPath -WorkDirectory $downloadRoot
            Copy-Item -LiteralPath $sourceSvg.FullName -Destination (Join-Path $sourceCopy $sourceSvg.Name) -Force
            $generatedMappings.Add("exe:$($mapping.Exe)=icons/$outputName.png")
            $convertedCount++
            Write-Host "Готово: $($mapping.Exe) <- $($sourceSvg.Name)" -ForegroundColor Green
        }
        catch {
            Write-Host "Не удалось преобразовать $($mapping.Exe): $($_.Exception.Message)" -ForegroundColor Yellow
        }
    }

    if ($convertedCount -eq 0) {
        throw 'Не удалось подготовить ни одной иконки. Проверь доступность интернета и Edge/Chrome.'
    }

    # Keep unrelated user mappings, replacing only keys managed by this importer.
    $managedKeys = @($mappingSpecs | ForEach-Object { ('exe:' + $_.Exe).ToLowerInvariant() })
    $preserved = @()
    if (Test-Path -LiteralPath $mappingPath) {
        foreach ($line in Get-Content -LiteralPath $mappingPath -Encoding UTF8) {
            $trimmed = $line.Trim()
            if ([string]::IsNullOrWhiteSpace($trimmed) -or $trimmed.StartsWith('#')) {
                $preserved += $line
                continue
            }
            $equals = $trimmed.IndexOf('=')
            if ($equals -lt 1) { $preserved += $line; continue }
            $key = $trimmed.Substring(0, $equals).Trim().ToLowerInvariant()
            if ($managedKeys -notcontains $key) { $preserved += $line }
        }
    }
    $newLines = @($preserved + '' + '# WhiteSur mappings generated by Graphite Dock 0.13.4 optional importer.' + $generatedMappings.ToArray())
    [System.IO.File]::WriteAllLines($mappingPath, $newLines, [System.Text.UTF8Encoding]::new($false))

    foreach ($licenseName in @('COPYING', 'LICENSE', 'LICENSE.txt', 'README.md')) {
        $licenseSource = Join-Path $sourceRoot.FullName $licenseName
        if (Test-Path -LiteralPath $licenseSource -PathType Leaf) {
            $destinationName = if ($licenseName -eq 'README.md') { 'UPSTREAM-README.md' } else { 'UPSTREAM-' + $licenseName }
            Copy-Item -LiteralPath $licenseSource -Destination (Join-Path $ThemeDirectory $destinationName) -Force
        }
    }

    $sourceHash = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash
    $info = @(
        'WhiteSur upstream icon import',
        'Official source: https://github.com/vinceliuice/WhiteSur-icon-theme',
        "Downloaded archive: $downloadSource",
        "Archive SHA-256: $sourceHash",
        "Imported app icons: $convertedCount",
        'SVG originals are retained under source/apps/scalable.',
        'Raster PNGs are used by Graphite Dock WIC icon loading.'
    )
    [System.IO.File]::WriteAllLines((Join-Path $ThemeDirectory 'IMPORT-INFO.txt'), $info, [System.Text.UTF8Encoding]::new($false))

    Write-Host ''
    Write-Host "Импорт завершён. Подготовлено иконок: $convertedCount" -ForegroundColor Green
    Write-Host "Папка темы: $ThemeDirectory" -ForegroundColor Cyan
    Write-Host 'Закрой и заново запусти Graphite Dock, чтобы перечитать PNG и mappings.txt.' -ForegroundColor Cyan
}
catch {
    Write-Error $_.Exception.Message
    exit 1
}
finally {
    if (Test-Path -LiteralPath $downloadRoot) {
        Remove-Item -LiteralPath $downloadRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}
