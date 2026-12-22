<#
.SYNOPSIS
    OSF Identity Local-PC Helper for Windows.

.DESCRIPTION
    Provides local filesystem superpowers that the browser Pack Maker sandbox cannot touch:
      - Open the visual Pack Maker (offline HTML or GitHub Pages fallback)
      - Auto-find CharGenMenu / Creation Kit .json and .npc presets across Documents, Starfield Data, and MO2
      - Inspect Documents\My Games\Starfield\SFSE\Logs\OSF Identity.log with resolved NPC names
      - Scan installed OSF Identity packs across Starfield Data / MO2 for alphabetical conflicts and missing mod plugins
      - Install a Pack Maker .zip cleanly into an MO2 mods folder and immediately check for conflicts
      - Extract .json / .npc presets from downloaded Nexus .7z / .rar / .zip archives

    Works on both built-in Windows PowerShell 5.1 and PowerShell 7+.

.EXAMPLE
    .\osf-pack-maker.ps1 -Open
    Opens the visual Pack Maker in your default browser.

.EXAMPLE
    .\osf-pack-maker.ps1 -FindPresets
    Lists all CharGenMenu / CK presets found in Documents, Starfield Data, and MO2.

.EXAMPLE
    .\osf-pack-maker.ps1 -CheckLog
    Diagnoses your latest OSF Identity.log (shadowed packs, missing mods, skipped presets).

.EXAMPLE
    .\osf-pack-maker.ps1 -CheckConflicts -ModsPath "C:\Modding\Starfield\MO2\mods"
    Simulates OSF Identity alphabetical conflict selection and checks for missing plugin dependencies.

.EXAMPLE
    .\osf-pack-maker.ps1 -InstallZip .\My_Pack.zip -ModsPath "C:\Modding\Starfield\MO2\mods"
    Installs a Pack Maker ZIP as a standalone MO2 mod and checks for conflicts.

.EXAMPLE
    .\osf-pack-maker.ps1 -ExtractArchive .\Downloaded_Preset.7z
    Extracts .json / .npc preset files from a Nexus .7z / .rar / .zip archive.
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [switch]$Open,
    [switch]$AutoLaunch,
    [switch]$Serve,
    [int]$Port = 0,
    [switch]$NoBrowser,
    [switch]$Menu,
    [switch]$FindPresets,
    [switch]$Explore,
    [switch]$CheckLog,
    [string]$LogPath = '',
    [switch]$CheckConflicts,
    [string]$ModsPath = '',
    [string]$GameDataPath = '',
    [string]$PluginsTxtPath = '',
    [string]$PacksPath = '',
    [string]$InstallZip = '',
    [switch]$Force,
    [string]$ExtractArchive = '',
    [string]$OutDir = '',
    [string]$CatalogPath = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$scriptDir = $PSScriptRoot
$localHtml = Join-Path $scriptDir 'OSF-Identity-Pack-Maker.html'
$pagesUrl = 'https://ozooma10.github.io/OSF-Identity/'
$resolvedCatalogPath = if ($CatalogPath) { [IO.Path]::GetFullPath($CatalogPath) } else { Join-Path $scriptDir 'catalog.json' }

function Get-StarfieldDocumentsDir {
    $docs = [Environment]::GetFolderPath('MyDocuments')
    if (-not $docs) { return '' }
    return Join-Path $docs 'My Games\Starfield'
}

function Get-DefaultGameDataPath {
    if ($GameDataPath) { return [IO.Path]::GetFullPath($GameDataPath) }
    if ($env:XSE_SF_GAME_PATH) {
        $cand = Join-Path $env:XSE_SF_GAME_PATH 'Data'
        if (Test-Path -LiteralPath $cand -PathType Container) { return $cand }
    }
    $steamDefault = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Data'
    if (Test-Path -LiteralPath $steamDefault -PathType Container) { return $steamDefault }
    foreach ($regPath in @(
        'HKLM:\SOFTWARE\WOW6432Node\Bethesda Softworks\Starfield',
        'HKLM:\SOFTWARE\Bethesda Softworks\Starfield'
    )) {
        try {
            $props = Get-ItemProperty -LiteralPath $regPath -ErrorAction Stop
            $instProp = $props.PSObject.Properties['Installed Path']
            if ($null -ne $instProp -and $instProp.Value) {
                $cand = Join-Path ([string]$instProp.Value) 'Data'
                if (Test-Path -LiteralPath $cand -PathType Container) { return $cand }
            }
        } catch { }
    }
    return ''
}

function Get-DefaultPluginsTxtPath {
    if ($PluginsTxtPath) { return [IO.Path]::GetFullPath($PluginsTxtPath) }
    if ($env:LOCALAPPDATA) {
        return Join-Path $env:LOCALAPPDATA 'Starfield\Plugins.txt'
    }
    return ''
}

function Test-RunningUnderUsvfs {
    try {
        $proc = [System.Diagnostics.Process]::GetCurrentProcess()
        foreach ($mod in $proc.Modules) {
            if ($mod.ModuleName -match '^usvfs_') { return $true }
        }
    } catch { }
    return $false
}

function Get-EffectiveModsPath {
    if ($ModsPath) { return [IO.Path]::GetFullPath($ModsPath) }
    if ($env:XSE_SF_MODS_PATH -and (Test-Path -LiteralPath $env:XSE_SF_MODS_PATH -PathType Container)) {
        return [IO.Path]::GetFullPath($env:XSE_SF_MODS_PATH)
    }
    return ''
}

function Load-CatalogIndex {
    $byKey = @{}
    if (-not (Test-Path -LiteralPath $resolvedCatalogPath -PathType Leaf)) { return $byKey }
    $raw = Get-Content -LiteralPath $resolvedCatalogPath -Raw -Encoding UTF8 | ConvertFrom-Json
    foreach ($npc in $raw.npcs) {
        $key = "$($npc.p.ToLowerInvariant()):$($npc.id.ToUpperInvariant())"
        $byKey[$key] = $npc
    }
    return $byKey
}

function Resolve-NpcLabel {
    param([hashtable]$CatalogIndex, [string]$Plugin, [string]$HexId)
    $padded = $HexId.ToUpperInvariant().PadLeft(8, '0')
    $key = "$($Plugin.ToLowerInvariant()):$padded"
    if ($CatalogIndex.ContainsKey($key)) {
        return "$($CatalogIndex[$key].n) ($Plugin`:$padded)"
    }
    return "$Plugin`:$padded"
}

$windowsReservedNames = [Collections.Generic.HashSet[string]]::new(
    [string[]]@(
        'CON', 'PRN', 'AUX', 'NUL',
        'COM1', 'COM2', 'COM3', 'COM4', 'COM5', 'COM6', 'COM7', 'COM8', 'COM9',
        'LPT1', 'LPT2', 'LPT3', 'LPT4', 'LPT5', 'LPT6', 'LPT7', 'LPT8', 'LPT9'
    ),
    [StringComparer]::OrdinalIgnoreCase
)

function Fold-Ascii {
    param([string]$Text)
    if ([string]::IsNullOrEmpty($Text)) { return '' }
    $chars = $Text.ToCharArray()
    for ($i = 0; $i -lt $chars.Length; $i++) {
        $c = [int]$chars[$i]
        if ($c -ge 65 -and $c -le 90) { $chars[$i] = [char]($c + 32) }
    }
    return [string]::new($chars)
}

function Assert-UnderPath {
    param([string]$Path, [string]$AllowedRoot, [string]$Label)
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\', '/')
    $root = [IO.Path]::GetFullPath($AllowedRoot).TrimEnd('\', '/')
    if (-not $full.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to access path outside ${Label}: $full"
    }
}

function Test-SafePackName {
    param([string]$Name)
    if ([string]::IsNullOrWhiteSpace($Name) -or $Name.Length -gt 100) { return $false }
    if ($Name -ne $Name.Trim()) { return $false }
    if ($Name -eq '.' -or $Name -eq '..' -or $Name.StartsWith('.') -or $Name.EndsWith('.')) { return $false }
    if ($Name -match '[<>:"/\\|?*\x00-\x1f\x7f]') { return $false }
    $stem = ($Name -split '\.')[0]
    if ($windowsReservedNames.Contains($stem)) { return $false }
    return $true
}

function Test-SafeArchiveRelativePath {
    param([string]$NormalizedPath)
    if ([string]::IsNullOrEmpty($NormalizedPath)) { return $false }
    if ($NormalizedPath.StartsWith('/') -or $NormalizedPath.EndsWith('/')) { return $false }
    if ($NormalizedPath -match '[<>:"\\|?*\x00-\x1f\x7f]') { return $false }
    foreach ($seg in ($NormalizedPath -split '/')) {
        if ([string]::IsNullOrEmpty($seg) -or $seg -eq '.' -or $seg -eq '..') { return $false }
        if ($seg.EndsWith('.') -or $seg.EndsWith(' ')) { return $false }
        $stem = ($seg -split '\.')[0]
        if ($windowsReservedNames.Contains($stem)) { return $false }
    }
    return $true
}

function Test-PluginName {
    param([string]$Name)
    if ([string]::IsNullOrWhiteSpace($Name) -or $Name.Length -le 4 -or $Name.Length -gt 260) { return $false }
    if ($Name -match '[<>:"/\\|?*\x00-\x1f\x7f]') { return $false }
    if ($Name.StartsWith('.') -or $Name.EndsWith('.')) { return $false }
    $stem = ($Name -split '\.')[0]
    if ($windowsReservedNames.Contains($stem)) { return $false }
    $l = Fold-Ascii $Name
    return ($l.EndsWith('.esm') -or $l.EndsWith('.esp') -or $l.EndsWith('.esl'))
}

function Parse-LocalFormId {
    param([string]$Text)
    if ([string]::IsNullOrEmpty($Text) -or $Text -notmatch '^[0-9A-Fa-f]{1,8}$') { return $null }
    $val = [Convert]::ToUInt32($Text, 16)
    if ($val -gt 0x00FFFFFF) { return $null }
    return $val
}

function Invoke-FindPresets {
    $roots = [Collections.Generic.List[object]]::new()
    $docsDir = Get-StarfieldDocumentsDir
    if ($docsDir) {
        $docsPresetDir = Join-Path $docsDir 'Data\SFSE\Plugins\Chargen\Presets'
        if (Test-Path -LiteralPath $docsPresetDir -PathType Container) {
            $roots.Add([PSCustomObject]@{ Source = 'Documents (My Games)'; Path = $docsPresetDir })
        }
    }
    $gameData = Get-DefaultGameDataPath
    if ($gameData) {
        $gamePresetDir = Join-Path $gameData 'SFSE\Plugins\Chargen\Presets'
        if (Test-Path -LiteralPath $gamePresetDir -PathType Container) {
            $roots.Add([PSCustomObject]@{ Source = 'Starfield Data'; Path = $gamePresetDir })
        }
    }
    $mo2Mods = Get-EffectiveModsPath
    if ($mo2Mods) {
        $overwriteDir = Join-Path (Split-Path -Path $mo2Mods -Parent) 'overwrite\SFSE\Plugins\Chargen\Presets'
        if (Test-Path -LiteralPath $overwriteDir -PathType Container) {
            $roots.Add([PSCustomObject]@{ Source = 'MO2 Overwrite'; Path = $overwriteDir })
        }
        foreach ($mod in (Get-ChildItem -LiteralPath $mo2Mods -Directory -ErrorAction SilentlyContinue)) {
            $pDir = Join-Path $mod.FullName 'SFSE\Plugins\Chargen\Presets'
            if (Test-Path -LiteralPath $pDir -PathType Container) {
                $roots.Add([PSCustomObject]@{ Source = "MO2 Mod: $($mod.Name)"; Path = $pDir })
            }
        }
    }

    Write-Host '=== CharGenMenu / CK Presets on This PC ===' -ForegroundColor Magenta
    if ($roots.Count -eq 0) {
        Write-Host 'No CharGenMenu Presets folders found in Documents, Starfield Data, or MO2.' -ForegroundColor Yellow
        Write-Host "Expected path: $docsPresetDir"
        return 0
    }

    $total = 0
    foreach ($r in $roots) {
        $files = @(Get-ChildItem -LiteralPath $r.Path -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Extension.ToLowerInvariant() -in @('.json', '.npc') } |
            Sort-Object LastWriteTime -Descending)
        Write-Host ''
        Write-Host "[$($r.Source)] $($r.Path) ($($files.Count) file(s))" -ForegroundColor Cyan
        foreach ($f in $files) {
            $kb = [Math]::Round($f.Length / 1024.0, 1)
            Write-Host ("  - {0,-38} {1,7} KB   {2}" -f $f.Name, $kb, $f.LastWriteTime.ToString('yyyy-MM-dd HH:mm'))
            $total++
        }
        if ($Explore) {
            Start-Process -FilePath 'explorer.exe' -ArgumentList $r.Path
        }
    }
    Write-Host ''
    Write-Host "Found $total preset file(s) across $($roots.Count) folder(s)." -ForegroundColor Green
    return $total
}

function Invoke-CheckLog {
    $docsDir = Get-StarfieldDocumentsDir
    $targetLog = if ($LogPath) {
        [IO.Path]::GetFullPath($LogPath)
    } elseif ($docsDir) {
        Join-Path $docsDir 'SFSE\Logs\OSF Identity.log'
    } else {
        ''
    }
    if (-not $targetLog -or -not (Test-Path -LiteralPath $targetLog -PathType Leaf)) {
        throw "OSF Identity.log not found at: $targetLog"
    }

    $catalogIndex = Load-CatalogIndex
    $lines = Get-Content -LiteralPath $targetLog -Encoding UTF8

    $version = ''
    $overview = ''
    $overviewWinning = 0
    $applySummary = ''
    $armed = $false
    $winners = [Collections.Generic.List[object]]::new()
    $shadowed = [Collections.Generic.List[object]]::new()
    $issues = [Collections.Generic.List[object]]::new()
    $runtimeWarnings = [Collections.Generic.List[string]]::new()
    $critical = [Collections.Generic.List[string]]::new()

    foreach ($raw in $lines) {
        $line = $raw.Trim()
        if (-not $line) { continue }

        if ($line -match 'OSF Identity v([0-9.]+)') { $version = $Matches[1]; continue }
        if ($line.Contains('[PackScanner] startup scan complete; overlay runtime armed') -or
            $line.Contains('[PackScanner] startup scan found no active assignments; overlay runtime armed')) { $armed = $true; continue }
        if ($line -match '\[PackScanner\] preset selection overview:\s*(\d+)\s+winning,\s*(\d+)\s+unevaluated') {
            $overview = "$($Matches[1]) winning, $($Matches[2]) unevaluated"
            $overviewWinning = [int]$Matches[1]
            continue
        }
        if ($line -match '\[PackScanner\] preset selection overview:\s*(\d+)\s+valid,\s*(\d+)\s+winning,\s*(\d+)\s+shadowed') {
            $overview = "$($Matches[2]) winning, $($Matches[3]) shadowed"
            $overviewWinning = [int]$Matches[2]
            continue
        }
        if ($line -match '\[PackScanner\] preset selection overview:\s*(.+)$') { $overview = $Matches[1]; continue }
        if ($line -match '\[OverlayRuntime\] startup apply complete:\s*(.+)$') { $applySummary = $Matches[1]; continue }

        if ($line -match "\[PackScanner\] preset winner:\s*base=0x([0-9A-Fa-f]+)\s+target\s+([^:]+):([0-9A-Fa-f]{1,8})\s+pack='(.+?)'\s+preset='(.+)'$") {
            $winners.Add([PSCustomObject]@{
                Label = (Resolve-NpcLabel -CatalogIndex $catalogIndex -Plugin $Matches[2] -HexId $Matches[3])
                Pack  = $Matches[4]
                Preset = $Matches[5]
            })
            continue
        }
        if ($line -match "\[PackScanner\] preset loser:\s*base=0x([0-9A-Fa-f]+)\s+target\s+([^:]+):([0-9A-Fa-f]{1,8})\s+pack='(.+?)'\s+preset='(.+?)'\s+is shadowed by (?:alphabetically earlier )?pack='(.+?)'\s+preset='(.+)'(?: reason=(pin|priority|alphabetical))?$") {
            $shadowed.Add([PSCustomObject]@{
                Label      = (Resolve-NpcLabel -CatalogIndex $catalogIndex -Plugin $Matches[2] -HexId $Matches[3])
                LosingPack = $Matches[4]
                WinningPack = $Matches[6]
                Reason = $Matches[8]
            })
            continue
        }
        if ($line -match "\[PackScanner\] preset rejected:\s*preset='(.+?)'\s+unresolved dependency field='([^']*)'\s+value='([^']*)'\s+code='([^']+)'\s+detail='(.*)'$") {
            $rejected = [PSCustomObject]@{
                Kind = 'rejected'; Preset = $Matches[1]; Code = $Matches[4]; Value = $Matches[3]; Detail = $Matches[5]
            }
            # One line is logged per missing slider. Show one issue per preset.
            $same = $null
            if ($rejected.Code -eq 'bone_slider_not_found') {
                $same = $issues | Where-Object { $_.Code -eq $rejected.Code -and $_.Preset -eq $rejected.Preset } | Select-Object -First 1
            }
            if ($same) { $same.Value += ", $($rejected.Value)" } else { $issues.Add($rejected) }
            continue
        }
        if ($line -match '\[PackScanner\] (discovery|studio discovery|preset) issue:\s*(.+?):(\d+):\s*([a-z0-9_]+)\s*\((.+?)\)?$') {
            $issues.Add([PSCustomObject]@{
                Kind = $Matches[1]; Preset = $Matches[2]; Code = $Matches[4]; Value = ''; Detail = $Matches[5]
            })
            continue
        }
        if ($line -match '\[PackScanner\] assignment skipped:\s*target\s+([^:]+):(\d+)\s+(.+)$') {
            $hex = ([uint32]$Matches[2]).ToString('X8')
            $issues.Add([PSCustomObject]@{
                Kind = 'skipped'
                Preset = (Resolve-NpcLabel -CatalogIndex $catalogIndex -Plugin $Matches[1] -HexId $hex)
                Code = 'assignment_skipped'
                Value = $Matches[1]
                Detail = $Matches[3]
            })
            continue
        }
        if (($line.Contains('[OverlayRuntime]') -or $line.Contains('[FaceTextureCompositor]') -or
             $line.Contains('[ManagerConfig]') -or $line.Contains('[IdentityService]') -or
             $line.Contains('[NpcPreviewStage]') -or $line.Contains('[SettingsBridge]')) -and
            ($line.Contains('[W]') -or $line.Contains('[WARN]'))) {
            $runtimeWarnings.Add($line)
            continue
        }
        if ($line.Contains('[CRITICAL]') -or $line.Contains('[C]') -or $line.Contains('[E]') -or
            $line.Contains('save protection unavailable') -or $line.Contains('appearance runtime disabled')) {
            $critical.Add($line)
        }
    }

    Write-Host '=== OSF Identity Log Diagnostics ===' -ForegroundColor Magenta
    Write-Host "Log: $targetLog"
    if ($version) { Write-Host "Version: $version" }
    if ($overview) { Write-Host "Selection: $overview" -ForegroundColor Cyan }
    if ($applySummary) { Write-Host "Startup apply: $applySummary" -ForegroundColor Cyan }
    Write-Host ("Runtime armed: {0}" -f $(if ($armed) { 'YES' } else { 'NO' })) -ForegroundColor $(if ($armed) { 'Green' } else { 'Yellow' })

    if ($critical.Count -gt 0) {
        Write-Host ''
        Write-Host "Critical / Engine Errors ($($critical.Count)):" -ForegroundColor Red
        foreach ($c in $critical) { Write-Host "  [!] $c" -ForegroundColor Red }
    }
    if ($shadowed.Count -gt 0) {
        Write-Host ''
        Write-Host "Shadowed Presets ($($shadowed.Count)):" -ForegroundColor Yellow
        foreach ($s in $shadowed) {
            Write-Host "  [SHADOWED] $($s.Label): '$($s.LosingPack)' lost to '$($s.WinningPack)'" -ForegroundColor Yellow
            $hint = switch ($s.Reason) {
                'pin'          { 'An NPC pin wins. Change the look in People or choose Automatic.' }
                'priority'     { 'Pack priority wins. Move the preferred pack higher in Packs.' }
                'alphabetical' { 'Folder names broke the tie. Set the order in Packs.' }
                default        { 'Check the selected look in People and the priority order in Packs.' }
            }
            Write-Host "             $hint" -ForegroundColor DarkGray
        }
    }
    if ($issues.Count -gt 0) {
        Write-Host ''
        Write-Host "Skipped / Rejected Presets ($($issues.Count)):" -ForegroundColor Red
        foreach ($i in $issues) {
            $valNote = if ($i.Value) { " [$($i.Value)]" } else { '' }
            Write-Host "  [SKIP] $($i.Preset) ($($i.Code))$valNote - $($i.Detail)" -ForegroundColor Red
            if ($i.Code -eq 'bone_slider_not_found') {
                Write-Host '         Fix: Install the face slider mod this preset was made with (such as Facial Preset Settings) and fully restart Starfield.' -ForegroundColor DarkGray
            }
        }
    }
    if ($runtimeWarnings.Count -gt 0) {
        Write-Host ''
        Write-Host "Runtime Warnings ($($runtimeWarnings.Count)):" -ForegroundColor Yellow
        foreach ($w in $runtimeWarnings) { Write-Host "  [WARN] $w" -ForegroundColor Yellow }
    }
    if ($winners.Count -gt 0) {
        Write-Host ''
        Write-Host "Active Winners ($($winners.Count)):" -ForegroundColor Green
        foreach ($w in $winners) {
            Write-Host "  [WIN] $($w.Label) <- $($w.Pack)" -ForegroundColor Green
        }
    } elseif ($overviewWinning -gt 0) {
        Write-Host ''
        Write-Host "Active Winners ($overviewWinning): Release logs record the total winner count and shadowed conflicts; run -CheckConflicts to list every installed pack offline." -ForegroundColor DarkGray
    }
    if ($critical.Count -eq 0 -and $shadowed.Count -eq 0 -and $issues.Count -eq 0 -and $runtimeWarnings.Count -eq 0 -and $armed) {
        Write-Host ''
        Write-Host 'No pack issues detected in this log.' -ForegroundColor Green
    }
}

function Get-AvailablePluginFiles {
    param([string]$DataDir, [string]$Mo2ModsDir)
    $plugins = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    if ($DataDir -and (Test-Path -LiteralPath $DataDir -PathType Container)) {
        foreach ($f in (Get-ChildItem -LiteralPath $DataDir -File -ErrorAction SilentlyContinue)) {
            if (Test-PluginName $f.Name) { [void]$plugins.Add($f.Name) }
        }
    }
    if ($Mo2ModsDir -and (Test-Path -LiteralPath $Mo2ModsDir -PathType Container)) {
        foreach ($mod in (Get-ChildItem -LiteralPath $Mo2ModsDir -Directory -ErrorAction SilentlyContinue)) {
            foreach ($f in (Get-ChildItem -LiteralPath $mod.FullName -File -ErrorAction SilentlyContinue)) {
                if (Test-PluginName $f.Name) { [void]$plugins.Add($f.Name) }
            }
        }
        $ow = Join-Path (Split-Path -Path $Mo2ModsDir -Parent) 'overwrite'
        if (Test-Path -LiteralPath $ow -PathType Container) {
            foreach ($f in (Get-ChildItem -LiteralPath $ow -File -ErrorAction SilentlyContinue)) {
                if (Test-PluginName $f.Name) { [void]$plugins.Add($f.Name) }
            }
        }
    }
    return ,$plugins
}

function Invoke-CheckConflicts {
    param([string]$OverrideModsPath = '', [string]$OverridePacksPath = '')

    $catalogIndex = Load-CatalogIndex
    $dataDir = Get-DefaultGameDataPath
    $mo2Mods = if ($OverrideModsPath) { [IO.Path]::GetFullPath($OverrideModsPath) } else { Get-EffectiveModsPath }
    $explicitPacks = if ($OverridePacksPath) { [IO.Path]::GetFullPath($OverridePacksPath) } elseif ($PacksPath) { [IO.Path]::GetFullPath($PacksPath) } else { '' }

    $packRoots = [Collections.Generic.List[object]]::new()
    if ($explicitPacks) {
        if (-not (Test-Path -LiteralPath $explicitPacks -PathType Container)) {
            throw "Packs directory not found: $explicitPacks"
        }
        $packRoots.Add([PSCustomObject]@{ Source = 'Packs'; Path = $explicitPacks })
    } else {
        if ($dataDir) {
            $dp = Join-Path $dataDir 'SFSE\Plugins\OSF\Identity\Packs'
            if (Test-Path -LiteralPath $dp -PathType Container) {
                $packRoots.Add([PSCustomObject]@{ Source = 'Starfield Data'; Path = $dp })
            }
        }
        if ($mo2Mods) {
            foreach ($mod in (Get-ChildItem -LiteralPath $mo2Mods -Directory -ErrorAction SilentlyContinue | Sort-Object Name)) {
                $mp = Join-Path $mod.FullName 'SFSE\Plugins\OSF\Identity\Packs'
                if (Test-Path -LiteralPath $mp -PathType Container) {
                    $packRoots.Add([PSCustomObject]@{ Source = "MO2: $($mod.Name)"; Path = $mp })
                }
            }
            $owPacks = Join-Path (Split-Path -Path $mo2Mods -Parent) 'overwrite\SFSE\Plugins\OSF\Identity\Packs'
            if (Test-Path -LiteralPath $owPacks -PathType Container) {
                $packRoots.Add([PSCustomObject]@{ Source = 'MO2 Overwrite'; Path = $owPacks })
            }
        }
    }

    $availablePlugins = Get-AvailablePluginFiles -DataDir $dataDir -Mo2ModsDir $mo2Mods
    $canCheckPlugins = ($availablePlugins.Count -gt 0)

    $candidates = [Collections.Generic.List[object]]::new()
    $layoutIssues = [Collections.Generic.List[string]]::new()
    $missingDeps = [Collections.Generic.List[string]]::new()

    foreach ($root in $packRoots) {
        foreach ($stray in (Get-ChildItem -LiteralPath $root.Path -File -ErrorAction SilentlyContinue)) {
            $layoutIssues.Add("[$($root.Source)] Stray file directly in Packs/: $($stray.Name) (must be inside a pack folder)")
        }
        foreach ($packDir in (Get-ChildItem -LiteralPath $root.Path -Directory -ErrorAction SilentlyContinue)) {
            $packId = $packDir.Name
            foreach ($rf in (Get-ChildItem -LiteralPath $packDir.FullName -File -ErrorAction SilentlyContinue)) {
                $ext = $rf.Extension.ToLowerInvariant()
                if ($ext -eq '.npc' -or (($ext -eq '.json' -or $ext -eq '.ref') -and $null -ne (Parse-LocalFormId $rf.BaseName))) {
                    $layoutIssues.Add("[$($root.Source)] Preset at pack root '$packId/$($rf.Name)' (must be under <OwningPlugin>/)")
                }
            }
            $perPackTargets = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
            foreach ($pluginDir in (Get-ChildItem -LiteralPath $packDir.FullName -Directory -ErrorAction SilentlyContinue)) {
                if (-not (Test-PluginName $pluginDir.Name)) {
                    $layoutIssues.Add("[$($root.Source)] Invalid plugin directory '$packId/$($pluginDir.Name)' (must end in .esm/.esp/.esl)")
                    continue
                }
                foreach ($file in (Get-ChildItem -LiteralPath $pluginDir.FullName -File -ErrorAction SilentlyContinue)) {
                    $ext = $file.Extension.ToLowerInvariant()
                    if ($ext -ne '.json' -and $ext -ne '.npc' -and $ext -ne '.ref') { continue }
                    $fid = Parse-LocalFormId $file.BaseName
                    if ($null -eq $fid) {
                        $layoutIssues.Add("[$($root.Source)] Invalid hex FormID filename '$packId/$($pluginDir.Name)/$($file.Name)'")
                        continue
                    }
                    $hex = $fid.ToString('X8')
                    $tKey = "$($pluginDir.Name.ToLowerInvariant()):$hex"
                    if (-not $perPackTargets.Add($tKey)) {
                        $layoutIssues.Add("[$($root.Source)] Duplicate target inside pack '$packId' for $($pluginDir.Name):$hex")
                        continue
                    }

                    # Check JSON Dependencies against local plugins if Data/MO2 is visible
                    if ($canCheckPlugins) {
                        if (-not $availablePlugins.Contains($pluginDir.Name)) {
                            $missingDeps.Add("[$packId] Target plugin '$($pluginDir.Name)' not found in Data/ or MO2 mods")
                        }
                        if ($ext -eq '.json') {
                            try {
                                $doc = Get-Content -LiteralPath $file.FullName -Raw -Encoding UTF8 | ConvertFrom-Json
                                $depProp = if ($null -ne $doc) { $doc.PSObject.Properties['Dependencies'] } else { $null }
                                if ($null -ne $depProp -and $null -ne $depProp.Value) {
                                    foreach ($dep in @($depProp.Value)) {
                                        if ($dep -and -not $availablePlugins.Contains([string]$dep)) {
                                            $missingDeps.Add("[$packId/$($pluginDir.Name)/$($file.Name)] Required mod plugin '$dep' not found in Data/ or MO2 mods")
                                        }
                                    }
                                }
                            } catch {
                                $layoutIssues.Add("[$($root.Source)] Could not parse JSON '$packId/$($pluginDir.Name)/$($file.Name)': $($_.Exception.Message)")
                            }
                        }
                    }

                    $candidates.Add([PSCustomObject]@{
                        TargetKey = $tKey
                        Plugin    = $pluginDir.Name
                        HexId     = $hex
                        PackId    = $packId
                        Source    = $root.Source
                        FileName  = $file.Name
                    })
                }
            }
        }
    }

    Write-Host '=== OSF Identity Installed Pack Audit ===' -ForegroundColor Magenta
    Write-Host "Scanned $($packRoots.Count) pack location(s); found $($candidates.Count) preset assignment(s)."
    if (-not $explicitPacks -and $mo2Mods) {
        Write-Host 'Note: scans all mod folders under MO2\mods (including mods currently disabled in your MO2 profile).' -ForegroundColor DarkGray
    }

    $grouped = @($candidates | Group-Object -Property TargetKey)
    $conflictCount = 0
    foreach ($g in ($grouped | Sort-Object Name)) {
        # Exact OSF Identity alphabetical ordering (mirrors ManagerConfig.cpp):
        # ASCII-folded PackId (ordinal), raw PackId (ordinal), plugin, then local FormID.
        $orderedList = [Collections.Generic.List[object]]::new()
        foreach ($item in $g.Group) { $orderedList.Add($item) }
        $orderedList.Sort([Comparison[object]]{
            param($a, $b)
            $c = [StringComparer]::Ordinal.Compare((Fold-Ascii $a.PackId), (Fold-Ascii $b.PackId))
            if ($c -ne 0) { return $c }
            $c = [StringComparer]::Ordinal.Compare($a.PackId, $b.PackId)
            if ($c -ne 0) { return $c }
            $c = [StringComparer]::Ordinal.Compare((Fold-Ascii $a.Plugin), (Fold-Ascii $b.Plugin))
            if ($c -ne 0) { return $c }
            $c = [StringComparer]::Ordinal.Compare($a.Plugin, $b.Plugin)
            if ($c -ne 0) { return $c }
            return [StringComparer]::Ordinal.Compare($a.HexId, $b.HexId)
        })
        $ordered = @($orderedList)
        if ($ordered.Count -gt 1) {
            $conflictCount++
            $winner = $ordered[0]
            $label = Resolve-NpcLabel -CatalogIndex $catalogIndex -Plugin $winner.Plugin -HexId $winner.HexId
            Write-Host ''
            Write-Host "[CONFLICT] $label" -ForegroundColor Yellow
            Write-Host "  WINNER:   $($winner.PackId) ($($winner.Source))" -ForegroundColor Green
            for ($i = 1; $i -lt $ordered.Count; $i++) {
                $loser = $ordered[$i]
                Write-Host "  SHADOWED: $($loser.PackId) ($($loser.Source))" -ForegroundColor DarkYellow
            }
        }
    }

    if ($layoutIssues.Count -gt 0) {
        Write-Host ''
        Write-Host "Pack Layout Issues ($($layoutIssues.Count)):" -ForegroundColor Red
        foreach ($li in $layoutIssues) { Write-Host "  [!] $li" -ForegroundColor Red }
    }
    if ($missingDeps.Count -gt 0) {
        Write-Host ''
        Write-Host "Missing Plugin Dependencies ($($missingDeps.Count)):" -ForegroundColor Yellow
        foreach ($md in ($missingDeps | Select-Object -Unique)) { Write-Host "  [!] $md" -ForegroundColor Yellow }
    }

    Write-Host ''
    Write-Host ("Summary: {0} NPC(s) configured, {1} multi-pack conflict(s), {2} layout issue(s), {3} missing plugin warning(s)." -f $grouped.Count, $conflictCount, $layoutIssues.Count, $missingDeps.Count) -ForegroundColor Cyan

    return [PSCustomObject]@{
        TargetCount   = $grouped.Count
        ConflictCount = $conflictCount
        LayoutIssues  = $layoutIssues.Count
        MissingDeps   = $missingDeps.Count
    }
}

function Invoke-InstallZip {
    $zipFull = [IO.Path]::GetFullPath($InstallZip)
    if (-not (Test-Path -LiteralPath $zipFull -PathType Leaf)) {
        throw "Pack ZIP not found: $zipFull"
    }
    $targetMods = Get-EffectiveModsPath
    if (-not $targetMods) {
        throw 'Specify -ModsPath "C:\path\to\MO2\mods" (or set XSE_SF_MODS_PATH).'
    }
    if (-not (Test-Path -LiteralPath $targetMods -PathType Container)) {
        throw "MO2 mods directory does not exist: $targetMods"
    }

    $disallowedPackExtensions = [Collections.Generic.HashSet[string]]::new(
        [string[]]@('.dll', '.exe', '.pdb', '.lib', '.obj', '.ba2', '.esm', '.esp', '.esl', '.ps1', '.bat', '.cmd', '.vbs', '.js'),
        [StringComparer]::OrdinalIgnoreCase
    )
    $packNames = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $stagedEntries = [Collections.Generic.List[object]]::new()
    $presetCount = 0
    $hasFomodMetadata = $false
    $archive = [IO.Compression.ZipFile]::OpenRead($zipFull)
    try {
        foreach ($entry in $archive.Entries) {
            if ($entry.Name -eq '') { continue }
            $norm = $entry.FullName.Replace('\', '/').TrimStart('/')
            if (-not (Test-SafeArchiveRelativePath $norm)) {
                throw "Unsafe path in archive: $norm"
            }
            $rel = if ($norm.StartsWith('Data/', [StringComparison]::OrdinalIgnoreCase)) {
                $norm.Substring(5)
            } else {
                $norm
            }
            if (-not (Test-SafeArchiveRelativePath $rel)) {
                throw "Unsafe relative path in archive: $norm"
            }
            $entryExt = [IO.Path]::GetExtension($rel)
            if ($entryExt -and $disallowedPackExtensions.Contains($entryExt)) {
                throw "Refusing to install disallowed binary/script/plugin entry from pack archive: $norm"
            }
            if ($rel -ieq 'fomod/info.xml' -or $rel -ieq 'fomod/ModuleConfig.xml') {
                $hasFomodMetadata = $true
                continue
            }
            if (-not $rel.StartsWith('SFSE/Plugins/OSF/Identity/Packs/', [StringComparison]::OrdinalIgnoreCase)) {
                throw "Unexpected entry outside SFSE/Plugins/OSF/Identity/Packs/ in pack archive: $norm"
            }
            $subParts = $rel.Substring('SFSE/Plugins/OSF/Identity/Packs/'.Length) -split '/'
            if ($subParts.Count -lt 2 -or -not (Test-SafePackName $subParts[0])) {
                throw "Invalid pack folder name in archive entry: $norm"
            }
            if ($rel -match '^SFSE/Plugins/OSF/Identity/Packs/([^/]+)/([^/]+\.(?:esm|esp|esl))/([0-9A-Fa-f]{1,8})\.(json|npc|ref)$') {
                if (-not (Test-PluginName $Matches[2])) {
                    throw "Invalid owning plugin folder in archive entry: $norm"
                }
                [void]$packNames.Add($Matches[1])
                $presetCount++
            }
            $stagedEntries.Add([PSCustomObject]@{ FullName = $entry.FullName; RelativePath = $rel })
        }
    } finally {
        $archive.Dispose()
    }

    if ($presetCount -eq 0 -or $packNames.Count -eq 0) {
        throw "Archive '$zipFull' does not contain an OSF Identity pack (expected SFSE/Plugins/OSF/Identity/Packs/<PackName>/<Plugin>/<LocalFormID>.<json|npc|ref>)."
    }

    $modFolderName = if ($packNames.Count -eq 1) {
        @($packNames)[0]
    } else {
        [IO.Path]::GetFileNameWithoutExtension($zipFull)
    }
    if (-not (Test-SafePackName $modFolderName)) {
        throw "Refusing to install into unsafe mod folder name: '$modFolderName'"
    }
    $destModDir = Join-Path $targetMods $modFolderName
    Assert-UnderPath -Path $destModDir -AllowedRoot $targetMods -Label 'MO2 mods directory'
    if (Test-Path -LiteralPath $destModDir) {
        if (-not $Force) {
            throw "Mod folder already exists: $destModDir (pass -Force to overwrite)."
        }
        # Preserve MO2's meta.ini when overwriting an existing mod folder.
        foreach ($child in (Get-ChildItem -LiteralPath $destModDir -Force -ErrorAction SilentlyContinue)) {
            if ($child.Name -ieq 'meta.ini') { continue }
            Remove-Item -LiteralPath $child.FullName -Recurse -Force
        }
    }

    [void][IO.Directory]::CreateDirectory($destModDir)
    $relByFullName = @{}
    foreach ($se in $stagedEntries) { $relByFullName[$se.FullName] = $se.RelativePath }

    $archive2 = [IO.Compression.ZipFile]::OpenRead($zipFull)
    try {
        foreach ($entry in $archive2.Entries) {
            if ($entry.Name -eq '') { continue }
            if (-not $relByFullName.ContainsKey($entry.FullName)) { continue }
            $rel = $relByFullName[$entry.FullName]
            $destPath = Join-Path $destModDir ($rel -replace '/', '\')
            Assert-UnderPath -Path $destPath -AllowedRoot $destModDir -Label 'installed mod directory'
            $parent = Split-Path -Path $destPath -Parent
            if ($parent) {
                Assert-UnderPath -Path $parent -AllowedRoot $destModDir -Label 'installed mod directory'
                [void][IO.Directory]::CreateDirectory($parent)
            }
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $destPath, $true)
        }
    } finally {
        $archive2.Dispose()
    }

    Write-Host "[OK] Installed $presetCount preset(s) into MO2 mod folder: $destModDir" -ForegroundColor Green
    if ($hasFomodMetadata) {
        Write-Host 'Note: This pack includes a FOMOD installer. Installed all NPCs; install the ZIP directly through MO2 to pick individual NPCs.' -ForegroundColor Cyan
    }
    Write-Host ''
    [void](Invoke-CheckConflicts -OverrideModsPath $targetMods)
}

function Invoke-ExtractArchive {
    $arcFull = [IO.Path]::GetFullPath($ExtractArchive)
    if (-not (Test-Path -LiteralPath $arcFull -PathType Leaf)) {
        throw "Archive not found: $arcFull"
    }
    $stem = [IO.Path]::GetFileNameWithoutExtension($arcFull)
    $destRoot = if ($OutDir) {
        [IO.Path]::GetFullPath($OutDir)
    } else {
        Join-Path (Split-Path -Path $arcFull -Parent) "${stem}_presets"
    }
    $tempStage = Join-Path ([IO.Path]::GetTempPath()) ("osf-extract-" + [Guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory($tempStage)
    try {
        $ext = [IO.Path]::GetExtension($arcFull).ToLowerInvariant()
        if ($ext -eq '.zip') {
            $zipArc = [IO.Compression.ZipFile]::OpenRead($arcFull)
            try {
                $idx = 0
                foreach ($entry in $zipArc.Entries) {
                    if ($entry.Name -eq '') { continue }
                    $norm = $entry.FullName.Replace('\', '/').TrimStart('/')
                    if ($norm.Contains('__MACOSX/')) { continue }
                    $eExt = [IO.Path]::GetExtension($entry.Name).ToLowerInvariant()
                    $eNameLower = $entry.Name.ToLowerInvariant()
                    if (($eExt -ne '.json' -and $eExt -ne '.npc') -or ($eNameLower -in @('manifest.json', 'package.json', 'metadata.json'))) {
                        continue
                    }
                    if ($entry.Length -le 0 -or $entry.Length -gt 33554432) { continue }
                    $safeBase = [IO.Path]::GetFileName($entry.Name)
                    if ([string]::IsNullOrWhiteSpace($safeBase) -or $safeBase -match '[<>:"/\\|?*\x00-\x1f\x7f]') { continue }
                    $subDir = Join-Path $tempStage ("e$idx")
                    [void][IO.Directory]::CreateDirectory($subDir)
                    $staged = Join-Path $subDir $safeBase
                    Assert-UnderPath -Path $staged -AllowedRoot $tempStage -Label 'extraction staging directory'
                    [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $staged, $true)
                    $idx++
                }
            } finally {
                $zipArc.Dispose()
            }
        } else {
            $sevenZipCmd = Get-Command '7z.exe' -ErrorAction SilentlyContinue
            $sevenZipExe = if ($sevenZipCmd) {
                $sevenZipCmd.Source
            } elseif (Test-Path -LiteralPath 'C:\Program Files\7-Zip\7z.exe' -PathType Leaf) {
                'C:\Program Files\7-Zip\7z.exe'
            } elseif (Test-Path -LiteralPath 'C:\Program Files (x86)\7-Zip\7z.exe' -PathType Leaf) {
                'C:\Program Files (x86)\7-Zip\7z.exe'
            } else {
                ''
            }
            $tarCmd = Get-Command 'tar.exe' -ErrorAction SilentlyContinue
            $tarExe = if ($tarCmd) { $tarCmd.Source } else { '' }
            if ($sevenZipExe) {
                & $sevenZipExe x "-o$tempStage" -y $arcFull | Out-Null
                if ($LASTEXITCODE -ne 0) { throw "7-Zip extraction failed with exit code $LASTEXITCODE." }
            } elseif ($tarExe) {
                & $tarExe -xf $arcFull -C $tempStage
                if ($LASTEXITCODE -ne 0) { throw "Windows tar.exe could not extract '$arcFull'. Install 7-Zip or extract manually." }
            } else {
                throw "Neither 7-Zip nor tar.exe was found to extract '$arcFull'."
            }
        }

        $presets = @(Get-ChildItem -LiteralPath $tempStage -Recurse -File | Where-Object {
            $e = $_.Extension.ToLowerInvariant()
            ($e -eq '.json' -or $e -eq '.npc') -and ($_.Name.ToLowerInvariant() -notin @('manifest.json','package.json','metadata.json'))
        })
        if ($presets.Count -eq 0) {
            throw "No .json or .npc preset files found inside: $arcFull"
        }

        [void][IO.Directory]::CreateDirectory($destRoot)
        $copied = [Collections.Generic.List[string]]::new()
        foreach ($p in $presets) {
            $target = Join-Path $destRoot $p.Name
            $n = 1
            while (Test-Path -LiteralPath $target) {
                $target = Join-Path $destRoot ("{0}_{1}{2}" -f $p.BaseName, $n, $p.Extension)
                $n++
            }
            Copy-Item -LiteralPath $p.FullName -Destination $target -Force
            $copied.Add($target)
        }

        Write-Host "[OK] Extracted $($copied.Count) preset(s) to: $destRoot" -ForegroundColor Green
        foreach ($c in $copied) { Write-Host "  - $([IO.Path]::GetFileName($c))" }
        Write-Host 'Drag these files into OSF Identity Pack Maker to build your pack.'
    } finally {
        if (Test-Path -LiteralPath $tempStage) {
            Remove-Item -LiteralPath $tempStage -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

function Invoke-OpenPackMaker {
    if (Test-Path -LiteralPath $localHtml -PathType Leaf) {
        Start-Process -FilePath $localHtml
        Write-Host "Opened offline OSF Identity Pack Maker: $localHtml" -ForegroundColor Cyan
    } else {
        Start-Process -FilePath $pagesUrl
        Write-Host "Opened OSF Identity Pack Maker web app: $pagesUrl" -ForegroundColor Cyan
    }
}

# ---------------------------------------------------------------------------
# Live MO2 / USVFS Loopback Bridge Server (-Serve / auto-detected under MO2)
# ---------------------------------------------------------------------------

$officialImplicitMasters = [Collections.Generic.HashSet[string]]::new(
    [string[]]@(
        'Starfield.esm',
        'Constellation.esm',
        'OldMars.esm',
        'BlueprintShips-Starfield.esm',
        'SFBGS003.esm',
        'SFBGS004.esm',
        'SFBGS006.esm',
        'SFBGS007.esm',
        'SFBGS008.esm',
        'SFBGS00D.esm',
        'SFBGS050.esm',
        'ShatteredSpace.esm'
    ),
    [StringComparer]::OrdinalIgnoreCase
)

function Compare-PackIdOrdinal {
    param([string]$Left, [string]$Right)
    $c = [StringComparer]::Ordinal.Compare((Fold-Ascii $Left), (Fold-Ascii $Right))
    if ($c -ne 0) { return $c }
    return [StringComparer]::Ordinal.Compare($Left, $Right)
}

function Get-LiveEnvironmentSnapshot {
    $dataDir = Get-DefaultGameDataPath
    $pluginsPath = Get-DefaultPluginsTxtPath
    $docsDir = Get-StarfieldDocumentsDir
    $logFile = if ($LogPath) {
        [IO.Path]::GetFullPath($LogPath)
    } elseif ($docsDir) {
        Join-Path $docsDir 'SFSE\Logs\OSF Identity.log'
    } else {
        ''
    }
    $usvfs = Test-RunningUnderUsvfs

    # 1. Read Plugins.txt (virtualized per-profile by MO2 under USVFS)
    $pluginsTxtFound = $false
    $enabledInList = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $disabledInList = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $loadOrderIndex = @{}
    if ($pluginsPath -and (Test-Path -LiteralPath $pluginsPath -PathType Leaf)) {
        $pluginsTxtFound = $true
        $orderIdx = 0
        foreach ($rawLine in (Get-Content -LiteralPath $pluginsPath -Encoding UTF8 -ErrorAction SilentlyContinue)) {
            $line = ([string]$rawLine).Trim()
            if (-not $line -or $line.StartsWith('#')) { continue }
            $isEnabled = $line.StartsWith('*')
            $pName = if ($isEnabled) { $line.Substring(1).Trim() } else { $line }
            if (-not (Test-PluginName $pName)) { continue }
            $key = Fold-Ascii $pName
            if (-not $loadOrderIndex.ContainsKey($key)) {
                $loadOrderIndex[$key] = $orderIdx
                $orderIdx++
            }
            if ($isEnabled) {
                [void]$enabledInList.Add($pName)
                [void]$disabledInList.Remove($pName)
            } else {
                if (-not $enabledInList.Contains($pName)) {
                    [void]$disabledInList.Add($pName)
                }
            }
        }
    }

    # 2. Scan plugins actually present in virtualized Data\
    $pluginStatusByKey = @{}
    $pluginCanonicalName = @{}
    $moddedPlugins = [Collections.Generic.List[object]]::new()
    $enabledCount = 0
    $disabledCount = 0
    $osfIdentityInstalled = $false
    $charGenMenuInstalled = $false

    if ($dataDir -and (Test-Path -LiteralPath $dataDir -PathType Container)) {
        $osfIdentityInstalled = Test-Path -LiteralPath (Join-Path $dataDir 'SFSE\Plugins\OSF Identity.dll') -PathType Leaf
        $charGenMenuInstalled = (Test-Path -LiteralPath (Join-Path $dataDir 'SFSE\Plugins\sfee.dll') -PathType Leaf) -or (Test-Path -LiteralPath (Join-Path $dataDir 'SFSE\Plugins\CharGenMenu.dll') -PathType Leaf)

        $stringsDir = Join-Path $dataDir 'Strings'
        $dataPlugins = @(Get-ChildItem -LiteralPath $dataDir -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Extension.ToLowerInvariant() -in @('.esm', '.esp', '.esl') } |
            Sort-Object Name)

        foreach ($pf in $dataPlugins) {
            $pName = $pf.Name
            $key = Fold-Ascii $pName
            $isOfficial = $officialImplicitMasters.Contains($pName)
            $status = if ($enabledInList.Contains($pName)) {
                'enabled'
            } elseif ($isOfficial -and -not $disabledInList.Contains($pName)) {
                'enabled'
            } elseif (-not $pluginsTxtFound -and $isOfficial) {
                'enabled'
            } else {
                'disabled'
            }
            $pluginStatusByKey[$key] = $status
            $pluginCanonicalName[$key] = $pName
            if ($status -eq 'enabled') { $enabledCount++ } else { $disabledCount++ }

            if (-not $isOfficial) {
                $stem = [IO.Path]::GetFileNameWithoutExtension($pName)
                $hasStrings = $false
                if (Test-Path -LiteralPath $stringsDir -PathType Container) {
                    $hasStrings = Test-Path -LiteralPath (Join-Path $stringsDir "${stem}_en.strings") -PathType Leaf
                }
                $moddedPlugins.Add([PSCustomObject]@{
                    name       = $pName
                    status     = $status
                    sizeBytes  = [int64]$pf.Length
                    hasStrings = $hasStrings
                })
            }
        }
    }

    # 3. Scan active packs in virtualized Data\SFSE\Plugins\OSF\Identity\Packs\
    $activePacks = [Collections.Generic.List[object]]::new()
    $activeTargetsMap = @{} # "foldedplugin:HEX8" -> List[packName]
    if ($dataDir) {
        $packsRoot = Join-Path $dataDir 'SFSE\Plugins\OSF\Identity\Packs'
        if (Test-Path -LiteralPath $packsRoot -PathType Container) {
            foreach ($packDir in (Get-ChildItem -LiteralPath $packsRoot -Directory -ErrorAction SilentlyContinue | Sort-Object Name)) {
                $packId = $packDir.Name
                if (-not (Test-SafePackName $packId)) { continue }
                $packFiles = [Collections.Generic.List[object]]::new()
                foreach ($pluginDir in (Get-ChildItem -LiteralPath $packDir.FullName -Directory -ErrorAction SilentlyContinue | Sort-Object Name)) {
                    if (-not (Test-PluginName $pluginDir.Name)) { continue }
                    foreach ($f in (Get-ChildItem -LiteralPath $pluginDir.FullName -File -ErrorAction SilentlyContinue | Sort-Object Name)) {
                        $ext = $f.Extension.ToLowerInvariant()
                        if ($ext -ne '.json' -and $ext -ne '.npc' -and $ext -ne '.ref') { continue }
                        $fid = Parse-LocalFormId $f.BaseName
                        if ($null -eq $fid -or $fid -eq 0) { continue }
                        $hex = $fid.ToString('X8')
                        $tKey = "$(Fold-Ascii $pluginDir.Name):$hex"
                        if (-not $activeTargetsMap.ContainsKey($tKey)) {
                            $activeTargetsMap[$tKey] = [Collections.Generic.List[string]]::new()
                        }
                        if (-not $activeTargetsMap[$tKey].Contains($packId)) {
                            $activeTargetsMap[$tKey].Add($packId)
                        }
                        $packFiles.Add([PSCustomObject]@{
                            plugin      = $pluginDir.Name
                            localFormId = $hex
                            fileName    = $f.Name
                        })
                    }
                }
                if ($packFiles.Count -gt 0) {
                    $activePacks.Add([PSCustomObject]@{
                        packName    = $packId
                        presetCount = $packFiles.Count
                        files       = [object[]]@($packFiles)
                    })
                }
            }
        }
    }

    # 4. Scan CharGenMenu Presets (Data\ and Documents\)
    $presetList = [Collections.Generic.List[object]]::new()
    $presetSources = @()
    if ($dataDir) {
        $presetSources += [PSCustomObject]@{ Id = 'data'; Label = 'Active Data (MO2)'; Dir = (Join-Path $dataDir 'SFSE\Plugins\Chargen\Presets') }
    }
    $docsPresetDir = if ($docsDir) { Join-Path $docsDir 'Data\SFSE\Plugins\Chargen\Presets' } else { '' }
    if ($docsPresetDir -and (-not $dataDir -or ([IO.Path]::GetFullPath($docsPresetDir) -ine [IO.Path]::GetFullPath((Join-Path $dataDir 'SFSE\Plugins\Chargen\Presets'))))) {
        $presetSources += [PSCustomObject]@{ Id = 'docs'; Label = 'Documents (My Games)'; Dir = $docsPresetDir }
    }
    foreach ($src in $presetSources) {
        if (-not (Test-Path -LiteralPath $src.Dir -PathType Container)) { continue }
        $srcRootFull = [IO.Path]::GetFullPath($src.Dir).TrimEnd('\', '/')
        $files = @(Get-ChildItem -LiteralPath $src.Dir -File -Recurse -ErrorAction SilentlyContinue |
            Where-Object { $_.Extension.ToLowerInvariant() -in @('.json', '.npc') } |
            Sort-Object LastWriteTime -Descending)
        foreach ($f in $files) {
            $rel = [IO.Path]::GetFullPath($f.FullName).Substring($srcRootFull.Length).TrimStart('\', '/').Replace('\', '/')
            $presetList.Add([PSCustomObject]@{
                name        = $rel
                relPath     = $rel
                source      = $src.Id
                sourceLabel = $src.Label
                sizeBytes   = [int64]$f.Length
                modified    = $f.LastWriteTime.ToString('yyyy-MM-dd HH:mm')
            })
        }
    }

    return [PSCustomObject]@{
        usvfsDetected        = $usvfs
        dataDir              = $dataDir
        pluginsTxtPath       = $pluginsPath
        pluginsTxtFound      = $pluginsTxtFound
        logPath              = $logFile
        logAvailable         = [bool]($logFile -and (Test-Path -LiteralPath $logFile -PathType Leaf))
        osfIdentityInstalled = $osfIdentityInstalled
        charGenMenuInstalled = $charGenMenuInstalled
        enabledPluginCount   = $enabledCount
        disabledPluginCount  = $disabledCount
        pluginStatusByKey    = $pluginStatusByKey
        moddedPlugins        = [object[]]@($moddedPlugins)
        activePacks          = [object[]]@($activePacks)
        activeTargetsMap     = $activeTargetsMap
        presets              = [object[]]@($presetList)
        docsPresetDir        = $docsPresetDir
    }
}

function Parse-QueryString {
    param([string]$Query)
    $map = @{}
    if ([string]::IsNullOrEmpty($Query)) { return $map }
    $trimmed = $Query.TrimStart('?')
    foreach ($pair in ($trimmed -split '&')) {
        if (-not $pair) { continue }
        $eq = $pair.IndexOf('=')
        if ($eq -lt 0) {
            $k = [System.Uri]::UnescapeDataString($pair.Replace('+', ' '))
            $map[$k] = ''
        } else {
            $k = [System.Uri]::UnescapeDataString($pair.Substring(0, $eq).Replace('+', ' '))
            $v = [System.Uri]::UnescapeDataString($pair.Substring($eq + 1).Replace('+', ' '))
            $map[$k] = $v
        }
    }
    return $map
}

function Read-HttpRequest {
    param([System.Net.Sockets.NetworkStream]$Stream)
    $headerBytes = [Collections.Generic.List[byte]]::new()
    $buf = New-Object byte[] 4096
    $headerEnd = -1
    $leftover = New-Object byte[] 0
    $maxHeaderBytes = 32768

    while ($headerEnd -lt 0) {
        $n = $Stream.Read($buf, 0, $buf.Length)
        if ($n -le 0) { return $null }
        for ($i = 0; $i -lt $n; $i++) { $headerBytes.Add($buf[$i]) }
        if ($headerBytes.Count -gt $maxHeaderBytes) { throw 'HTTP headers too large' }
        $arr = $headerBytes.ToArray()
        for ($i = 0; $i -le ($arr.Length - 4); $i++) {
            if ($arr[$i] -eq 13 -and $arr[$i + 1] -eq 10 -and $arr[$i + 2] -eq 13 -and $arr[$i + 3] -eq 10) {
                $headerEnd = $i
                $remLen = $arr.Length - ($i + 4)
                if ($remLen -gt 0) {
                    $leftover = New-Object byte[] $remLen
                    [Array]::Copy($arr, $i + 4, $leftover, 0, $remLen)
                }
                break
            }
        }
    }

    $headerText = [System.Text.Encoding]::ASCII.GetString($headerBytes.ToArray(), 0, $headerEnd)
    $lines = $headerText -split "`r`n"
    if ($lines.Count -lt 1) { return $null }
    $reqParts = $lines[0] -split ' '
    if ($reqParts.Count -lt 2) { return $null }
    $method = $reqParts[0].ToUpperInvariant()
    $rawTarget = $reqParts[1]
    $qIdx = $rawTarget.IndexOf('?')
    $reqPath = if ($qIdx -ge 0) { $rawTarget.Substring(0, $qIdx) } else { $rawTarget }
    $reqQuery = if ($qIdx -ge 0) { $rawTarget.Substring($qIdx + 1) } else { '' }

    $headers = [Collections.Hashtable]::new([StringComparer]::OrdinalIgnoreCase)
    for ($i = 1; $i -lt $lines.Count; $i++) {
        $colon = $lines[$i].IndexOf(':')
        if ($colon -gt 0) {
            $hk = $lines[$i].Substring(0, $colon).Trim()
            $hv = $lines[$i].Substring($colon + 1).Trim()
            $headers[$hk] = $hv
        }
    }

    $contentLen = 0
    if ($headers.ContainsKey('Content-Length')) {
        if (-not [int]::TryParse([string]$headers['Content-Length'], [ref]$contentLen) -or $contentLen -lt 0 -or $contentLen -gt 67108864) {
            throw 'Invalid Content-Length'
        }
    }

    $bodyBytes = New-Object byte[] $contentLen
    $copied = 0
    if ($contentLen -gt 0) {
        if ($leftover.Length -gt 0) {
            $take = [Math]::Min($leftover.Length, $contentLen)
            [Array]::Copy($leftover, 0, $bodyBytes, 0, $take)
            $copied = $take
        }
        while ($copied -lt $contentLen) {
            $n = $Stream.Read($bodyBytes, $copied, $contentLen - $copied)
            if ($n -le 0) { break }
            $copied += $n
        }
    }

    return [PSCustomObject]@{
        Method  = $method
        Path    = $reqPath
        Query   = Parse-QueryString $reqQuery
        Headers = $headers
        Body    = $bodyBytes
    }
}

function Write-HttpResponse {
    param(
        [System.Net.Sockets.NetworkStream]$Stream,
        [int]$StatusCode,
        [string]$StatusText,
        [string]$ContentType,
        [byte[]]$BodyBytes
    )
    if ($null -eq $BodyBytes) { $BodyBytes = New-Object byte[] 0 }
    $hdr = "HTTP/1.1 $StatusCode $StatusText`r`n" +
           "Content-Type: $ContentType`r`n" +
           "Content-Length: $($BodyBytes.Length)`r`n" +
           "Cache-Control: no-store`r`n" +
           "X-Content-Type-Options: nosniff`r`n" +
           "Connection: close`r`n`r`n"
    $hdrBytes = [System.Text.Encoding]::ASCII.GetBytes($hdr)
    $Stream.Write($hdrBytes, 0, $hdrBytes.Length)
    if ($BodyBytes.Length -gt 0) {
        $Stream.Write($BodyBytes, 0, $BodyBytes.Length)
    }
    $Stream.Flush()
}

function Write-JsonResponse {
    param(
        [System.Net.Sockets.NetworkStream]$Stream,
        [int]$StatusCode,
        [string]$StatusText,
        [object]$Payload
    )
    $json = $Payload | ConvertTo-Json -Depth 8 -Compress
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($json)
    Write-HttpResponse -Stream $Stream -StatusCode $StatusCode -StatusText $StatusText -ContentType 'application/json; charset=utf-8' -BodyBytes $bytes
}

function Invoke-LiveBridgeServer {
    if (-not (Test-Path -LiteralPath $localHtml -PathType Leaf)) {
        throw "OSF-Identity-Pack-Maker.html not found next to osf-pack-maker.ps1: $localHtml"
    }

    $tokenBytes = New-Object byte[] 16
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    try { $rng.GetBytes($tokenBytes) } finally { $rng.Dispose() }
    $sessionToken = ([BitConverter]::ToString($tokenBytes) -replace '-', '').ToLowerInvariant()

    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
    $listener.Start()
    $boundPort = ([System.Net.IPEndPoint]$listener.LocalEndpoint).Port
    $allowedOrigin1 = "http://127.0.0.1:$boundPort"
    $allowedOrigin2 = "http://localhost:$boundPort"
    $launchUrl = "http://127.0.0.1:$boundPort/?token=$sessionToken"
    $utf8NoBom = [System.Text.UTF8Encoding]::new($false)

    $initSnap = Get-LiveEnvironmentSnapshot
    $modeTag = if ($initSnap.usvfsDetected) { 'MO2 USVFS Active' } else { 'Live Local Starfield Data' }

    Write-Host '=== OSF Identity Pack Maker — Live Load-Order Bridge ===' -ForegroundColor Magenta
    Write-Host "Mode:          $modeTag" -ForegroundColor Cyan
    Write-Host "Data folder:   $(if ($initSnap.dataDir) { $initSnap.dataDir } else { '(not found - pass -GameDataPath)' })"
    Write-Host "Plugins.txt:   $(if ($initSnap.pluginsTxtFound) { $initSnap.pluginsTxtPath } else { '(not found)' })"
    Write-Host "Active stats:  $($initSnap.enabledPluginCount) enabled plugins, $($initSnap.activePacks.Count) active pack(s), $($initSnap.presets.Count) CharGenMenu preset(s)"
    $finishLabel = if ($initSnap.usvfsDetected) { 'Finish & Unlock MO2' } else { 'Finish' }
    Write-Host "Press Ctrl+C or click '$finishLabel' in your browser to exit." -ForegroundColor DarkGray
    Write-Host "[OSF-BRIDGE-READY] url=$launchUrl"

    if (-not $NoBrowser) {
        Start-Process -FilePath $launchUrl
    }

    $keepRunning = $true
    try {
        while ($keepRunning) {
            if (-not $listener.Pending()) {
                Start-Sleep -Milliseconds 25
                continue
            }
            $client = $listener.AcceptTcpClient()
            try {
                $client.ReceiveTimeout = 15000
                $client.SendTimeout = 15000
                $stream = $client.GetStream()
                $req = Read-HttpRequest -Stream $stream
                if ($null -eq $req) { continue }

                # Verify Origin header if present (blocks cross-origin browser tab requests)
                if ($req.Headers.ContainsKey('Origin')) {
                    $orig = [string]$req.Headers['Origin']
                    if ($orig -ine $allowedOrigin1 -and $orig -ine $allowedOrigin2) {
                        Write-JsonResponse -Stream $stream -StatusCode 403 -StatusText 'Forbidden' -Payload @{ ok = $false; error = 'Cross-origin request rejected.' }
                        continue
                    }
                }

                # Serve main HTML bundle on GET /
                if ($req.Method -eq 'GET' -and ($req.Path -eq '/' -or $req.Path -eq '/index.html' -or $req.Path -eq '/OSF-Identity-Pack-Maker.html')) {
                    $htmlBytes = [IO.File]::ReadAllBytes($localHtml)
                    Write-HttpResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -ContentType 'text/html; charset=utf-8' -BodyBytes $htmlBytes
                    continue
                }

                if ($req.Path -eq '/favicon.ico') {
                    Write-HttpResponse -Stream $stream -StatusCode 204 -StatusText 'No Content' -ContentType 'image/x-icon' -BodyBytes (New-Object byte[] 0)
                    continue
                }

                # All /api/* endpoints require exact per-session X-OSF-Token header
                if (-not $req.Path.StartsWith('/api/')) {
                    Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = 'Unknown route.' }
                    continue
                }
                $hdrToken = if ($req.Headers.ContainsKey('X-OSF-Token')) { [string]$req.Headers['X-OSF-Token'] } else { '' }
                if ($hdrToken -cne $sessionToken) {
                    Write-JsonResponse -Stream $stream -StatusCode 403 -StatusText 'Forbidden' -Payload @{ ok = $false; error = 'Invalid or missing session token.' }
                    continue
                }

                if ($req.Method -eq 'POST' -and $req.Path -eq '/api/shutdown') {
                    Write-JsonResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -Payload @{ ok = $true; message = 'Bridge shutting down.' }
                    $keepRunning = $false
                    continue
                }

                if ($req.Method -eq 'GET' -and $req.Path -eq '/api/status') {
                    $snap = Get-LiveEnvironmentSnapshot
                    Write-JsonResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -Payload @{
                        ok                   = $true
                        usvfsDetected        = $snap.usvfsDetected
                        modeLabel            = if ($snap.usvfsDetected) { 'MO2 Virtual Data Connected' } else { 'Live Starfield Data Connected' }
                        gameDataPath         = $snap.dataDir
                        pluginsTxtPath       = $snap.pluginsTxtPath
                        pluginsTxtFound      = $snap.pluginsTxtFound
                        osfIdentityInstalled = $snap.osfIdentityInstalled
                        charGenMenuInstalled = $snap.charGenMenuInstalled
                        enabledPluginCount   = $snap.enabledPluginCount
                        disabledPluginCount  = $snap.disabledPluginCount
                        moddedPlugins        = [object[]]@($snap.moddedPlugins)
                        activePacks          = [object[]]@($snap.activePacks)
                        charGenPresetCount   = $snap.presets.Count
                        logAvailable         = $snap.logAvailable
                    }
                    continue
                }

                if ($req.Method -eq 'POST' -and $req.Path -eq '/api/check-assets') {
                    $bodyText = [System.Text.Encoding]::UTF8.GetString($req.Body)
                    $payload = if ($bodyText) { $bodyText | ConvertFrom-Json } else { $null }
                    $snap = Get-LiveEnvironmentSnapshot

                    $pluginResults = [Collections.Generic.List[object]]::new()
                    $reqPlugins = @(if ($null -ne $payload -and $null -ne $payload.PSObject.Properties['plugins'] -and $null -ne $payload.plugins) { $payload.plugins })
                    foreach ($p in $reqPlugins) {
                        $pStr = [string]$p
                        if (-not (Test-PluginName $pStr)) { continue }
                        $k = Fold-Ascii $pStr
                        $st = if ($snap.pluginStatusByKey.ContainsKey($k)) { $snap.pluginStatusByKey[$k] } else { 'missing' }
                        $pluginResults.Add([PSCustomObject]@{ plugin = $pStr; status = $st })
                    }

                    $textureResults = [Collections.Generic.List[object]]::new()
                    $reqTextures = @(if ($null -ne $payload -and $null -ne $payload.PSObject.Properties['textures'] -and $null -ne $payload.textures) { $payload.textures })
                    foreach ($tex in $reqTextures) {
                        $rawTex = [string]$tex
                        $normTex = $rawTex.Replace('\', '/').TrimStart('/')
                        $found = $false
                        if ($snap.dataDir -and (Test-SafeArchiveRelativePath $normTex) -and (Fold-Ascii $normTex).StartsWith('textures/') -and (Fold-Ascii $normTex).EndsWith('.dds')) {
                            $fullTex = Join-Path $snap.dataDir ($normTex -replace '/', '\')
                            try {
                                Assert-UnderPath -Path $fullTex -AllowedRoot $snap.dataDir -Label 'Starfield Data'
                                $found = Test-Path -LiteralPath $fullTex -PathType Leaf
                            } catch {
                                $found = $false
                            }
                        }
                        $textureResults.Add([PSCustomObject]@{
                            texture = $rawTex
                            status  = if ($found) { 'found_loose' } else { 'not_found_loose' }
                        })
                    }

                    $packName = if ($null -ne $payload -and $null -ne $payload.PSObject.Properties['packName']) { [string]$payload.packName } else { '' }
                    $targetResults = [Collections.Generic.List[object]]::new()
                    $reqTargets = @(if ($null -ne $payload -and $null -ne $payload.PSObject.Properties['targets'] -and $null -ne $payload.targets) { $payload.targets })
                    foreach ($t in $reqTargets) {
                        if ($null -eq $t) { continue }
                        $tp = [string]$t.plugin
                        $tid = Parse-LocalFormId ([string]$t.localFormId)
                        if (-not (Test-PluginName $tp) -or $null -eq $tid -or $tid -eq 0) { continue }
                        $hex = $tid.ToString('X8')
                        $tKey = "$(Fold-Ascii $tp):$hex"
                        $otherPacks = [Collections.Generic.List[string]]::new()
                        if ($snap.activeTargetsMap.ContainsKey($tKey)) {
                            foreach ($ap in $snap.activeTargetsMap[$tKey]) {
                                if (-not $packName -or $ap -cne $packName) {
                                    $otherPacks.Add($ap)
                                }
                            }
                        }
                        $shadowedBy = ''
                        $beats = [Collections.Generic.List[string]]::new()
                        if ($otherPacks.Count -gt 0) {
                            $sortedOthers = [Collections.Generic.List[string]]::new($otherPacks)
                            $sortedOthers.Sort([Comparison[string]]{ param($a, $b) Compare-PackIdOrdinal $a $b })
                            if ($packName) {
                                foreach ($op in $sortedOthers) {
                                    if ((Compare-PackIdOrdinal $op $packName) -lt 0) {
                                        if (-not $shadowedBy) { $shadowedBy = $op }
                                    } else {
                                        $beats.Add($op)
                                    }
                                }
                            } else {
                                $shadowedBy = $sortedOthers[0]
                            }
                        }
                        $targetResults.Add([PSCustomObject]@{
                            targetKey     = $tKey
                            plugin        = $tp
                            localFormId   = $hex
                            conflictPacks = [object[]]@($otherPacks)
                            shadowedBy    = $shadowedBy
                            beatsPacks    = [object[]]@($beats)
                        })
                    }

                    Write-JsonResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -Payload @{
                        ok       = $true
                        plugins  = [object[]]@($pluginResults)
                        textures = [object[]]@($textureResults)
                        targets  = [object[]]@($targetResults)
                    }
                    continue
                }

                if ($req.Method -eq 'GET' -and $req.Path -eq '/api/presets') {
                    $snap = Get-LiveEnvironmentSnapshot
                    Write-JsonResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -Payload @{
                        ok      = $true
                        presets = [object[]]@($snap.presets)
                    }
                    continue
                }

                if ($req.Method -eq 'GET' -and $req.Path -eq '/api/preset-file') {
                    $snap = Get-LiveEnvironmentSnapshot
                    $srcId = if ($req.Query.ContainsKey('source')) { [string]$req.Query['source'] } else { 'data' }
                    $fname = if ($req.Query.ContainsKey('name')) { ([string]$req.Query['name']).Replace('\', '/') } else { '' }
                    if (-not (Test-SafeArchiveRelativePath $fname)) {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = 'Invalid preset filename.' }
                        continue
                    }
                    $ext = [IO.Path]::GetExtension($fname).ToLowerInvariant()
                    if ($ext -ne '.json' -and $ext -ne '.npc') {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = 'Only .json and .npc presets may be read.' }
                        continue
                    }
                    $baseDir = if ($srcId -eq 'docs') { $snap.docsPresetDir } elseif ($snap.dataDir) { Join-Path $snap.dataDir 'SFSE\Plugins\Chargen\Presets' } else { '' }
                    if (-not $baseDir -or -not (Test-Path -LiteralPath $baseDir -PathType Container)) {
                        Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = 'Presets directory not found.' }
                        continue
                    }
                    $fullFile = Join-Path $baseDir ($fname -replace '/', '\')
                    Assert-UnderPath -Path $fullFile -AllowedRoot $baseDir -Label 'CharGenMenu Presets'
                    if (-not (Test-Path -LiteralPath $fullFile -PathType Leaf)) {
                        Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = 'Preset file not found.' }
                        continue
                    }
                    $rawBytes = [IO.File]::ReadAllBytes($fullFile)
                    Write-HttpResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -ContentType 'application/octet-stream' -BodyBytes $rawBytes
                    continue
                }

                if ($req.Method -eq 'GET' -and $req.Path -eq '/api/pack-file') {
                    $snap = Get-LiveEnvironmentSnapshot
                    $pPack = if ($req.Query.ContainsKey('pack')) { [string]$req.Query['pack'] } else { '' }
                    $pPlugin = if ($req.Query.ContainsKey('plugin')) { [string]$req.Query['plugin'] } else { '' }
                    $pFile = if ($req.Query.ContainsKey('file')) { [string]$req.Query['file'] } else { '' }
                    if (-not $snap.dataDir -or -not (Test-SafePackName $pPack) -or -not (Test-PluginName $pPlugin) -or $pFile -notmatch '^[0-9A-Fa-f]{1,8}\.(json|npc|ref)$') {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = 'Invalid pack preset path.' }
                        continue
                    }
                    $packsRoot = Join-Path $snap.dataDir 'SFSE\Plugins\OSF\Identity\Packs'
                    $fullFile = Join-Path (Join-Path (Join-Path $packsRoot $pPack) $pPlugin) $pFile
                    Assert-UnderPath -Path $fullFile -AllowedRoot $packsRoot -Label 'OSF Identity Packs'
                    if (-not (Test-Path -LiteralPath $fullFile -PathType Leaf)) {
                        Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = 'Pack preset file not found.' }
                        continue
                    }
                    $rawBytes = [IO.File]::ReadAllBytes($fullFile)
                    Write-HttpResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -ContentType 'application/octet-stream' -BodyBytes $rawBytes
                    continue
                }

                if ($req.Method -eq 'GET' -and ($req.Path -eq '/api/plugin-file' -or $req.Path -eq '/api/plugin-strings')) {
                    $snap = Get-LiveEnvironmentSnapshot
                    $pName = if ($req.Query.ContainsKey('name')) { [string]$req.Query['name'] } else { '' }
                    if (-not $snap.dataDir -or -not (Test-PluginName $pName)) {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = 'Invalid plugin filename.' }
                        continue
                    }
                    if ($req.Path -eq '/api/plugin-file') {
                        $fullPlugin = Join-Path $snap.dataDir $pName
                        Assert-UnderPath -Path $fullPlugin -AllowedRoot $snap.dataDir -Label 'Starfield Data'
                        if (-not (Test-Path -LiteralPath $fullPlugin -PathType Leaf)) {
                            Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = 'Plugin file not found in Data.' }
                            continue
                        }
                        $fi = Get-Item -LiteralPath $fullPlugin
                        if ($fi.Length -gt 67108864) {
                            Write-JsonResponse -Stream $stream -StatusCode 413 -StatusText 'Payload Too Large' -Payload @{ ok = $false; error = 'Plugin exceeds 64 MiB browser scan limit.' }
                            continue
                        }
                        $rawBytes = [IO.File]::ReadAllBytes($fullPlugin)
                        Write-HttpResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -ContentType 'application/octet-stream' -BodyBytes $rawBytes
                    } else {
                        $stem = [IO.Path]::GetFileNameWithoutExtension($pName)
                        $stringsRoot = Join-Path $snap.dataDir 'Strings'
                        $fullStrings = Join-Path $stringsRoot "${stem}_en.strings"
                        if (-not (Test-Path -LiteralPath $stringsRoot -PathType Container)) {
                            Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = 'Strings file not found.' }
                            continue
                        }
                        Assert-UnderPath -Path $fullStrings -AllowedRoot $stringsRoot -Label 'Starfield Strings'
                        if (-not (Test-Path -LiteralPath $fullStrings -PathType Leaf)) {
                            Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = 'Strings file not found.' }
                            continue
                        }
                        $rawBytes = [IO.File]::ReadAllBytes($fullStrings)
                        Write-HttpResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -ContentType 'application/octet-stream' -BodyBytes $rawBytes
                    }
                    continue
                }

                if ($req.Method -eq 'GET' -and $req.Path -eq '/api/log') {
                    $snap = Get-LiveEnvironmentSnapshot
                    if (-not $snap.logAvailable) {
                        Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = "OSF Identity.log not found at $($snap.logPath)." }
                        continue
                    }
                    $logText = Get-Content -LiteralPath $snap.logPath -Raw -Encoding UTF8
                    Write-JsonResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -Payload @{
                        ok   = $true
                        path = $snap.logPath
                        name = [IO.Path]::GetFileName($snap.logPath)
                        text = [string]$logText
                    }
                    continue
                }

                if ($req.Method -eq 'POST' -and $req.Path -eq '/api/save-pack') {
                    $snap = Get-LiveEnvironmentSnapshot
                    if (-not $snap.dataDir -or -not (Test-Path -LiteralPath $snap.dataDir -PathType Container)) {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = 'Starfield Data directory is not available.' }
                        continue
                    }
                    $bodyText = [System.Text.Encoding]::UTF8.GetString($req.Body)
                    $payload = $bodyText | ConvertFrom-Json
                    $packName = if ($null -ne $payload.PSObject.Properties['packName']) { [string]$payload.packName } else { '' }
                    $overwrite = [bool]($null -ne $payload.PSObject.Properties['overwrite'] -and $payload.overwrite)
                    $files = @(if ($null -ne $payload.PSObject.Properties['files'] -and $null -ne $payload.files) { $payload.files })

                    if (-not (Test-SafePackName $packName)) {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = "Invalid pack folder name: $packName" }
                        continue
                    }
                    if ($files.Count -eq 0) {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = 'Pack has no files to save.' }
                        continue
                    }

                    $packsRoot = Join-Path $snap.dataDir 'SFSE\Plugins\OSF\Identity\Packs'
                    [void][IO.Directory]::CreateDirectory($packsRoot)
                    $packDestDir = Join-Path $packsRoot $packName
                    Assert-UnderPath -Path $packDestDir -AllowedRoot $packsRoot -Label 'OSF Identity Packs'

                    if ((Test-Path -LiteralPath $packDestDir) -and -not $overwrite) {
                        Write-JsonResponse -Stream $stream -StatusCode 409 -StatusText 'Conflict' -Payload @{
                            ok            = $false
                            alreadyExists = $true
                            error         = "Pack folder '$packName' already exists in Data\SFSE\Plugins\OSF\Identity\Packs\. Confirm overwrite to replace it."
                        }
                        continue
                    }

                    # Validate every entry BEFORE writing anything
                    $validated = [Collections.Generic.List[object]]::new()
                    $badEntry = ''
                    foreach ($item in $files) {
                        $relPath = ([string]$item.relPath).Replace('\', '/').TrimStart('/')
                        if (-not (Test-SafeArchiveRelativePath $relPath)) {
                            $badEntry = "Unsafe file path: $relPath"
                            break
                        }
                        $isReadme = ($relPath -ceq 'README.txt')
                        $isPreset = ($relPath -match '^([^/]+\.(?:esm|esp|esl))/([0-9A-Fa-f]{1,8})\.(json|npc|ref)$') -and (Test-PluginName $Matches[1]) -and ($null -ne (Parse-LocalFormId $Matches[2]))
                        if (-not $isReadme -and -not $isPreset) {
                            $badEntry = "Disallowed pack entry: $relPath"
                            break
                        }
                        $rawBytes = [Convert]::FromBase64String([string]$item.base64)
                        if ($rawBytes.Length -eq 0 -or $rawBytes.Length -gt 33554432) {
                            $badEntry = "Invalid file size for: $relPath"
                            break
                        }
                        $destFile = Join-Path $packDestDir ($relPath -replace '/', '\')
                        Assert-UnderPath -Path $destFile -AllowedRoot $packDestDir -Label 'target pack directory'
                        $validated.Add([PSCustomObject]@{ DestPath = $destFile; Bytes = $rawBytes })
                    }
                    if ($badEntry) {
                        Write-JsonResponse -Stream $stream -StatusCode 400 -StatusText 'Bad Request' -Payload @{ ok = $false; error = $badEntry }
                        continue
                    }

                    if (Test-Path -LiteralPath $packDestDir) {
                        Remove-Item -LiteralPath $packDestDir -Recurse -Force
                    }
                    [void][IO.Directory]::CreateDirectory($packDestDir)
                    $packDestFull = [IO.Path]::GetFullPath($packDestDir).TrimEnd('\', '/')
                    foreach ($v in $validated) {
                        $parentDir = Split-Path -Path $v.DestPath -Parent
                        if ($parentDir -and ([IO.Path]::GetFullPath($parentDir).TrimEnd('\', '/') -ine $packDestFull)) {
                            Assert-UnderPath -Path $parentDir -AllowedRoot $packDestDir -Label 'target pack directory'
                            [void][IO.Directory]::CreateDirectory($parentDir)
                        }
                        # Write raw UTF-8 bytes directly (no BOM on PS 5.1 or PS 7+)
                        [IO.File]::WriteAllBytes($v.DestPath, $v.Bytes)
                    }

                    Write-JsonResponse -Stream $stream -StatusCode 200 -StatusText 'OK' -Payload @{
                        ok        = $true
                        packName  = $packName
                        destDir   = $packDestDir
                        fileCount = $validated.Count
                    }
                    continue
                }

                Write-JsonResponse -Stream $stream -StatusCode 404 -StatusText 'Not Found' -Payload @{ ok = $false; error = "Unknown API endpoint: $($req.Method) $($req.Path)" }
            } catch {
                try {
                    Write-JsonResponse -Stream $client.GetStream() -StatusCode 500 -StatusText 'Internal Server Error' -Payload @{ ok = $false; error = $_.Exception.Message }
                } catch { }
            } finally {
                try { $client.Close() } catch { }
            }
        }
    } finally {
        $listener.Stop()
        Write-Host '[OSF-BRIDGE-STOPPED]' -ForegroundColor DarkGray
    }
}

# ---------------------------------------------------------------------------
# Entry point dispatch
# ---------------------------------------------------------------------------

if ($Menu) {
    Write-Host '=== OSF Identity Local-PC Helper ===' -ForegroundColor Magenta
    Write-Host '  [1] Open visual Pack Maker in browser (offline)'
    Write-Host '  [2] Launch Pack Maker connected to live MO2 / Starfield load order'
    Write-Host '  [3] Find my CharGenMenu / CK presets on this PC'
    Write-Host '  [4] Inspect OSF Identity.log for issues & shadowed packs'
    Write-Host '  [5] Audit installed packs for alphabetical conflicts & missing mods'
    Write-Host '  [6] Install a Pack Maker .zip into MO2 mods'
    Write-Host '  [7] Extract .json/.npc presets from a Nexus .7z / .rar / .zip'
    $choice = (Read-Host 'Choose 1-7').Trim()
    switch ($choice) {
        '1' { Invoke-OpenPackMaker }
        '2' { Invoke-LiveBridgeServer }
        '3' { [void](Invoke-FindPresets) }
        '4' { Invoke-CheckLog }
        '5' { [void](Invoke-CheckConflicts) }
        '6' {
            $z = (Read-Host 'Path to Pack Maker .zip').Trim('"', ' ')
            $m = Get-EffectiveModsPath
            if (-not $m) { $m = (Read-Host 'Path to MO2 mods folder').Trim('"', ' ') }
            $InstallZip = $z; $ModsPath = $m
            Invoke-InstallZip
        }
        '7' {
            $a = (Read-Host 'Path to .7z / .rar / .zip archive').Trim('"', ' ')
            $ExtractArchive = $a
            Invoke-ExtractArchive
        }
        default { Write-Host 'Cancelled.' }
    }
    exit 0
}

if ($Serve) { Invoke-LiveBridgeServer; exit 0 }
if ($AutoLaunch) {
    if (Test-RunningUnderUsvfs) {
        Invoke-LiveBridgeServer
    } else {
        Invoke-OpenPackMaker
    }
    exit 0
}
if ($FindPresets) { [void](Invoke-FindPresets); exit 0 }
if ($CheckLog -or $LogPath) { Invoke-CheckLog; exit 0 }
if ($CheckConflicts) { [void](Invoke-CheckConflicts); exit 0 }
if ($InstallZip) { Invoke-InstallZip; exit 0 }
if ($ExtractArchive) { Invoke-ExtractArchive; exit 0 }

# Default or -Open
Invoke-OpenPackMaker
exit 0
