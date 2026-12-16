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
    [switch]$Menu,
    [switch]$FindPresets,
    [switch]$Explore,
    [switch]$CheckLog,
    [string]$LogPath = '',
    [switch]$CheckConflicts,
    [string]$ModsPath = '',
    [string]$GameDataPath = '',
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
    return ''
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
    $docsPresetDir = Join-Path (Get-StarfieldDocumentsDir) 'Data\SFSE\Plugins\CharGenMenu\Presets'
    if (Test-Path -LiteralPath $docsPresetDir -PathType Container) {
        $roots.Add([PSCustomObject]@{ Source = 'Documents (My Games)'; Path = $docsPresetDir })
    }
    $gameData = Get-DefaultGameDataPath
    if ($gameData) {
        $gamePresetDir = Join-Path $gameData 'SFSE\Plugins\CharGenMenu\Presets'
        if (Test-Path -LiteralPath $gamePresetDir -PathType Container) {
            $roots.Add([PSCustomObject]@{ Source = 'Starfield Data'; Path = $gamePresetDir })
        }
    }
    $mo2Mods = Get-EffectiveModsPath
    if ($mo2Mods) {
        $overwriteDir = Join-Path (Split-Path -Path $mo2Mods -Parent) 'overwrite\SFSE\Plugins\CharGenMenu\Presets'
        if (Test-Path -LiteralPath $overwriteDir -PathType Container) {
            $roots.Add([PSCustomObject]@{ Source = 'MO2 Overwrite'; Path = $overwriteDir })
        }
        foreach ($mod in (Get-ChildItem -LiteralPath $mo2Mods -Directory -ErrorAction SilentlyContinue)) {
            $pDir = Join-Path $mod.FullName 'SFSE\Plugins\CharGenMenu\Presets'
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
    $targetLog = if ($LogPath) {
        [IO.Path]::GetFullPath($LogPath)
    } else {
        Join-Path (Get-StarfieldDocumentsDir) 'SFSE\Logs\OSF Identity.log'
    }
    if (-not (Test-Path -LiteralPath $targetLog -PathType Leaf)) {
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
        if ($line.Contains('[PackScanner] startup scan complete; overlay runtime armed')) { $armed = $true; continue }
        if ($line -match '\[PackScanner\] preset selection overview:\s*(\d+)\s+valid,\s*(\d+)\s+winning,\s*(\d+)\s+shadowed') {
            $overview = "$($Matches[1]) valid, $($Matches[2]) winning, $($Matches[3]) shadowed"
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
        if ($line -match "\[PackScanner\] preset loser:\s*base=0x([0-9A-Fa-f]+)\s+target\s+([^:]+):([0-9A-Fa-f]{1,8})\s+pack='(.+?)'\s+preset='(.+?)'\s+is shadowed by alphabetically earlier pack='(.+?)'\s+preset='(.+)'$") {
            $shadowed.Add([PSCustomObject]@{
                Label      = (Resolve-NpcLabel -CatalogIndex $catalogIndex -Plugin $Matches[2] -HexId $Matches[3])
                LosingPack = $Matches[4]
                WinningPack = $Matches[6]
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
        if ($line -match '\[PackScanner\] (discovery|preset) issue:\s*(.+?):(\d+):\s*([a-z0-9_]+)\s*\((.+?)\)?$') {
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
        if ($line.Contains('[OverlayRuntime]') -and ($line.Contains('[W]') -or $line.Contains('[WARN]'))) {
            $runtimeWarnings.Add($line)
            continue
        }
        if ($line.Contains('[CRITICAL]') -or $line.Contains('[C]') -or $line.Contains('[E]') -or
            $line.Contains('save protection unavailable') -or $line.Contains('appearance runtime disabled') -or
            $line.Contains('refusing to load the plugin')) {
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
        Write-Host "Alphabetically Shadowed Packs ($($shadowed.Count)):" -ForegroundColor Yellow
        foreach ($s in $shadowed) {
            Write-Host "  [SHADOWED] $($s.Label): '$($s.LosingPack)' lost to '$($s.WinningPack)'" -ForegroundColor Yellow
            Write-Host "             Fix: Disable '$($s.WinningPack)' or rename '$($s.LosingPack)' to sort earlier (e.g. prefix with 00_)." -ForegroundColor DarkGray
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
            $dp = Join-Path $dataDir 'SFSE\Plugins\OSFIdentity\Packs'
            if (Test-Path -LiteralPath $dp -PathType Container) {
                $packRoots.Add([PSCustomObject]@{ Source = 'Starfield Data'; Path = $dp })
            }
        }
        if ($mo2Mods) {
            foreach ($mod in (Get-ChildItem -LiteralPath $mo2Mods -Directory -ErrorAction SilentlyContinue | Sort-Object Name)) {
                $mp = Join-Path $mod.FullName 'SFSE\Plugins\OSFIdentity\Packs'
                if (Test-Path -LiteralPath $mp -PathType Container) {
                    $packRoots.Add([PSCustomObject]@{ Source = "MO2: $($mod.Name)"; Path = $mp })
                }
            }
            $owPacks = Join-Path (Split-Path -Path $mo2Mods -Parent) 'overwrite\SFSE\Plugins\OSFIdentity\Packs'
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
                if ($ext -eq '.npc' -or ($ext -eq '.json' -and $null -ne (Parse-LocalFormId $rf.BaseName))) {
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
                    if ($ext -ne '.json' -and $ext -ne '.npc') { continue }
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
        # Exact OSF Identity alphabetical ordering (mirrors AssignmentSelection.cpp):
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
            if (-not $rel.StartsWith('SFSE/Plugins/OSFIdentity/Packs/', [StringComparison]::OrdinalIgnoreCase)) {
                throw "Unexpected entry outside SFSE/Plugins/OSFIdentity/Packs/ in pack archive: $norm"
            }
            $subParts = $rel.Substring('SFSE/Plugins/OSFIdentity/Packs/'.Length) -split '/'
            if ($subParts.Count -lt 2 -or -not (Test-SafePackName $subParts[0])) {
                throw "Invalid pack folder name in archive entry: $norm"
            }
            if ($rel -match '^SFSE/Plugins/OSFIdentity/Packs/([^/]+)/([^/]+\.(?:esm|esp|esl))/([0-9A-Fa-f]{1,8})\.(json|npc)$') {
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
        throw "Archive '$zipFull' does not contain an OSF Identity pack (expected SFSE/Plugins/OSFIdentity/Packs/<PackName>/<Plugin>/<LocalFormID>.<json|npc>)."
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
        Remove-Item -LiteralPath $destModDir -Recurse -Force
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
# Entry point dispatch
# ---------------------------------------------------------------------------

if ($Menu) {
    Write-Host '=== OSF Identity Local-PC Helper ===' -ForegroundColor Magenta
    Write-Host '  [1] Open visual Pack Maker in browser'
    Write-Host '  [2] Find my CharGenMenu / CK presets on this PC'
    Write-Host '  [3] Inspect OSF Identity.log for issues & shadowed packs'
    Write-Host '  [4] Audit installed packs for alphabetical conflicts & missing mods'
    Write-Host '  [5] Install a Pack Maker .zip into MO2 mods'
    Write-Host '  [6] Extract .json/.npc presets from a Nexus .7z / .rar / .zip'
    $choice = (Read-Host 'Choose 1-6').Trim()
    switch ($choice) {
        '1' { Invoke-OpenPackMaker }
        '2' { [void](Invoke-FindPresets) }
        '3' { Invoke-CheckLog }
        '4' { [void](Invoke-CheckConflicts) }
        '5' {
            $z = (Read-Host 'Path to Pack Maker .zip').Trim('"', ' ')
            $m = Get-EffectiveModsPath
            if (-not $m) { $m = (Read-Host 'Path to MO2 mods folder').Trim('"', ' ') }
            $InstallZip = $z; $ModsPath = $m
            Invoke-InstallZip
        }
        '6' {
            $a = (Read-Host 'Path to .7z / .rar / .zip archive').Trim('"', ' ')
            $ExtractArchive = $a
            Invoke-ExtractArchive
        }
        default { Write-Host 'Cancelled.' }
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
