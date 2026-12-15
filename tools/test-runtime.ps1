#requires -Version 7.2
[CmdletBinding()]
param(
    [string]$HarnessRoot = '',
    [string]$OutputDirectory = '',
    [switch]$SkipBuild,
    [switch]$SkipRevertCheck
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
if (-not $HarnessRoot) {
    $HarnessRoot = Join-Path (Split-Path $repoRoot -Parent) 'OSF Test Harness'
}
$HarnessRoot = [IO.Path]::GetFullPath($HarnessRoot)
if (-not (Test-Path -LiteralPath (Join-Path $HarnessRoot 'scripts\Common.ps1'))) {
    throw "[blocked] OSF Test Harness not found at: $HarnessRoot"
}

if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $repoRoot 'tmp\runtime-tests'
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
[IO.Directory]::CreateDirectory($OutputDirectory) | Out-Null

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'verify.ps1')
    if ($LASTEXITCODE -ne 0) {
        throw "verify.ps1 failed with exit code $LASTEXITCODE"
    }
}

$builtDll = Join-Path $repoRoot 'build\windows\x64\debug\OSF Identity.dll'
$builtPdb = Join-Path $repoRoot 'build\windows\x64\debug\OSF Identity.pdb'
if (-not (Test-Path -LiteralPath $builtDll -PathType Leaf)) {
    throw "[blocked] Built plugin DLL not found: $builtDll"
}
$builtDllHash = (Get-FileHash -LiteralPath $builtDll -Algorithm SHA256).Hash

$harnessDll = Join-Path $HarnessRoot 'build\bin\OSFTestHarness.dll'
if (-not (Test-Path -LiteralPath $harnessDll -PathType Leaf)) {
    throw "[blocked] Built OSFTestHarness.dll not found: $harnessDll"
}

function Read-SharedText([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return ''
    }
    $stream = $null
    $reader = $null
    try {
        $share = [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete
        $stream = [IO.FileStream]::new($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, $share)
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $true)
        return $reader.ReadToEnd()
    } finally {
        if ($reader) { $reader.Dispose() }
        if ($stream) { $stream.Dispose() }
    }
}

function Convert-ToVanillaCharGenJson([string]$SourcePath, [string]$DestPath, [bool]$StripAvm) {
    $doc = Get-Content -LiteralPath $SourcePath -Raw | ConvertFrom-Json -AsHashtable
    $doc['Dependencies'] = @('Starfield.esm')
    $doc['HeadParts'] = @($doc['HeadParts'] | Where-Object { $_ -like 'Starfield.esm|*' })
    if ($doc.ContainsKey('AdditionalSliders') -and $doc['AdditionalSliders'] -is [hashtable]) {
        $vanillaSliders = [ordered]@{}
        foreach ($key in @($doc['AdditionalSliders'].Keys)) {
            if ([int]$key -le 89) {
                $vanillaSliders[$key] = $doc['AdditionalSliders'][$key]
            }
        }
        $doc['AdditionalSliders'] = $vanillaSliders
    }
    if ($StripAvm) {
        $doc['HeadPartData'] = @()
    }
    [IO.File]::WriteAllText($DestPath, ($doc | ConvertTo-Json -Depth 20), [Text.UTF8Encoding]::new($false))
}

function Add-HighContrastAvmLayers([string]$SourcePath, [string]$DestPath) {
    $doc = Get-Content -LiteralPath $SourcePath -Raw | ConvertFrom-Json -AsHashtable
    $boldLayers = @(
        @{ Name = 'Cheeks1'; Value = @{ Value = 'Blush' }; ModulationValue = @{ Value = 'Berry_Dark' }; Intensity = 1.0 }
        @{ Name = 'Eyeshadow1'; Value = @{ Value = 'EyeShadow_Upper_01' }; ModulationValue = @{ Value = 'Clay' }; Intensity = 1.0 }
        @{ Name = 'Eyeliner1'; Value = @{ Value = 'Eyeliner_Upper_01' }; ModulationValue = @{ Value = 'Black' }; Intensity = 1.0 }
        @{ Name = 'Lipstick1'; Value = @{ Value = 'Lipstick_Soft' }; ModulationValue = @{ Value = 'Red' }; Intensity = 1.0 }
        @{ Name = 'Lipstick2'; Value = @{ Value = 'LipStain_Bottom' }; ModulationValue = @{ Value = 'Red_Dark' }; Intensity = 1.0 }
        @{ Name = 'ComplexionMask1'; Value = @{ Value = 'Veins' }; ModulationValue = @{ Value = 'Liver_Spots' }; Intensity = 1.0 }
    )
    $boldNames = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($b in $boldLayers) { [void]$boldNames.Add($b.Name) }
    $existing = @($doc['PostBlendFaceCustomization']['LayersA'] | Where-Object { -not $boldNames.Contains($_.Name) })
    $doc['PostBlendFaceCustomization']['LayersA'] = @($existing + $boldLayers)
    [IO.File]::WriteAllText($DestPath, ($doc | ConvertTo-Json -Depth 20), [Text.UTF8Encoding]::new($false))
}

function Stage-IdentityPacks([string]$PacksRoot) {
    [IO.Directory]::CreateDirectory($PacksRoot) | Out-Null

    # Pack 01: CK .npc presets for Sarah (00005983, HeadpartOnly + high-contrast AVM) and Andreja (000059A7, Sarah composite).
    $pack01 = Join-Path $PacksRoot '01-smoke-npc\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack01) | Out-Null
    Add-HighContrastAvmLayers (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-companion-smoke\Starfield.esm\00005983.npc') (Join-Path $pack01 '00005983.npc')
    Copy-Item -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-companion-smoke\Starfield.esm\000059A7.npc') -Destination $pack01 -Force

    # Pack 02: Alphabetical shadowing test (Sarah shadowed by 01-smoke-npc) + CharGenMenu v2 .json presets:
    # - 00005638.json (zero-AVM -> exercises immediate startup-ready path)
    # - 000143A0.json (12 AVM -> exercises CharGenMenu v2 .json + AVM compositing path)
    $pack02 = Join-Path $PacksRoot '02-vanilla-json\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack02) | Out-Null
    Copy-Item -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Packs\osf.identity-companion-smoke\Starfield.esm\00005983.npc') -Destination $pack02 -Force
    Convert-ToVanillaCharGenJson (Join-Path $repoRoot 'fixtures\osf-identity\Packs\lovely-companions\Starfield.esm\00005638.json') (Join-Path $pack02 '00005638.json') $true
    Convert-ToVanillaCharGenJson (Join-Path $repoRoot 'fixtures\osf-identity\Packs\lovely-companions\Starfield.esm\000143A0.json') (Join-Path $pack02 '000143A0.json') $false

    # Pack 03: Star Wars Genesis multi-layer AVM test presets (4-15 AVM layers; crank 000124AD to high-contrast AVM for close-up proof).
    $pack03 = Join-Path $PacksRoot '03-starwars\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack03) | Out-Null
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Packs\starwars-test\Starfield.esm') -Filter '*.npc' -File) {
        if ($file.Name -ieq '000124AD.npc') {
            Add-HighContrastAvmLayers $file.FullName (Join-Path $pack03 $file.Name)
        } else {
            Copy-Item -LiteralPath $file.FullName -Destination $pack03 -Force
        }
    }

    # Pack 04: Unmodified modded-dependency preset (Starfield_Hair+Beards_Z.esm) -> must fail closed and skip cleanly.
    $pack04 = Join-Path $PacksRoot '04-missing-dep\Starfield.esm'
    [IO.Directory]::CreateDirectory($pack04) | Out-Null
    Copy-Item -LiteralPath (Join-Path $repoRoot 'fixtures\osf-identity\Packs\lovely-companions\Starfield.esm\00005983.json') -Destination $pack04 -Force
}

$Scenario = 'IdentityBackgroundSmoke'
$Interactive = $false
$TranslationRegistration = $false

. (Join-Path $HarnessRoot 'scripts\Common.ps1')
. (Join-Path $HarnessRoot 'scripts\Environment.ps1')
. (Join-Path $HarnessRoot 'scripts\Reports.ps1')

$lock = $null
$outcome = 'blocked'
$message = 'Setup did not complete'
$exitCode = 2

try {
    [IO.Directory]::CreateDirectory($script:StateRoot) | Out-Null
    $lock = [IO.File]::Open((Join-Path $script:StateRoot 'runner.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)

    $script:ArtifactRoot = $OutputDirectory
    $null = Start-RunArtifacts $Scenario

    if (@(Get-GameProcess).Count) {
        throw '[blocked] An existing Starfield session is running; refusing to interrupt it.'
    }
    $moExe = Join-Path $script:Config.MO2 'ModOrganizer.exe'
    if (@(Get-Process -Name ModOrganizer -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $moExe }).Count) {
        throw '[blocked] Mod Organizer is open; close it normally before running automated tests.'
    }

    # Prepare isolated per-run state, save directory, MO2 profile, and staged test mod.
    $script:StateRoot = Join-Path $script:Run.path 'state'
    [IO.Directory]::CreateDirectory($script:StateRoot) | Out-Null

    $script:SaveRoot = Assert-ChildPath (Join-Path $script:GameDocuments 'OSFTestingFixture') (Join-Path $script:GameDocuments ('OSFTestingFixture\' + $script:Run.id))
    Write-JsonFile (Join-Path $script:SaveRoot '.osf-test-harness.json') @{ harnessRoot = $script:HarnessRoot }
    $script:Run.saveDirectory = $script:SaveRoot

    $testName = 'OSF Identity Testing ' + $script:Run.id
    $script:Config.TestProfile = $testName
    $script:ProfileRoot = Assert-ChildPath (Join-Path $script:Config.MO2 'profiles') (Join-Path $script:Config.MO2 ('profiles\' + $testName))
    $script:HarnessModName = $testName
    $script:AutoLoadModName = $testName
    $stagedModDir = Assert-ChildPath $script:ModRoot (Join-Path $script:ModRoot $testName)

    $sourceProfile = Join-Path $script:Config.MO2 ('profiles\' + $script:Config.SourceProfile)
    if (-not (Test-Path -LiteralPath (Join-Path $sourceProfile 'modlist.txt'))) {
        throw "[blocked] Source MO2 profile missing: $sourceProfile"
    }

    New-TemporaryMO2Directory profiles $script:ProfileRoot
    foreach ($file in Get-ChildItem -LiteralPath $sourceProfile -File) {
        Copy-Item -LiteralPath $file.FullName -Destination $script:ProfileRoot -Force
    }
    Write-JsonFile (Join-Path $script:ProfileRoot '.osf-test-harness.json') @{ harnessRoot = $script:HarnessRoot; scenario = $Scenario }

    New-TemporaryMO2Directory mods $stagedModDir
    $autoLoadSource = Join-Path $script:ModRoot 'Auto Load'
    if (-not (Test-Path -LiteralPath $autoLoadSource)) {
        throw "[blocked] Missing required dependency mod: $autoLoadSource"
    }
    Copy-Tree $autoLoadSource $stagedModDir

    $pluginsDir = Join-Path $stagedModDir 'SFSE\Plugins'
    [IO.Directory]::CreateDirectory($pluginsDir) | Out-Null
    Copy-Item -LiteralPath $harnessDll -Destination $pluginsDir -Force
    Copy-Item -LiteralPath $builtDll -Destination $pluginsDir -Force
    if (Test-Path -LiteralPath $builtPdb) {
        Copy-Item -LiteralPath $builtPdb -Destination $pluginsDir -Force
    }

    $packsRoot = Join-Path $pluginsDir 'OSFIdentity\Packs'
    Stage-IdentityPacks $packsRoot

    # Refuse shared overwrite shadowing our staged test DLL or packs.
    foreach ($file in Get-ChildItem -LiteralPath $stagedModDir -Recurse -File) {
        $relative = [IO.Path]::GetRelativePath($stagedModDir, $file.FullName)
        if ($relative -eq 'meta.ini' -or $relative -eq '.osf-temporary-mo2.json') { continue }
        if (Test-Path -LiteralPath (Join-Path $script:Config.MO2 ('overwrite\' + $relative))) {
            throw "[blocked] Shared MO2 overwrite shadows staged test file: $relative"
        }
    }

    $modLines = @(Get-Content -LiteralPath (Join-Path $sourceProfile 'modlist.txt') | ForEach-Object {
        $name = $_.TrimStart('+', '-')
        if ($name -match '^(OSF[ -]|OSFSettings|OSF-UI|CharacterStudio|Auto Load|Suit Protocol(?:\s|$)|Undelayed Launching(?:\s|$))') {
            '-' + $name
        } else {
            $_
        }
    })
    [IO.File]::WriteAllLines((Join-Path $script:ProfileRoot 'modlist.txt'), [string[]](@('+' + $testName) + $modLines), [Text.UTF8Encoding]::new($false))

    $settingsIni = Join-Path $script:ProfileRoot 'settings.ini'
    Set-IniValue $settingsIni 'General' 'LocalSaves' 'false'
    Set-IniValue $settingsIni 'General' 'LocalSettings' 'true'
    Set-IniValue $settingsIni 'custom_overwrites' ($script:Config.Executable.Replace(' ', '%20')) $testName
    $saveRelPath = [IO.Path]::GetRelativePath($script:GameDocuments, $script:SaveRoot) + '\'
    foreach ($iniName in @('Starfield.ini', 'StarfieldCustom.ini')) {
        Set-IniValue (Join-Path $script:ProfileRoot $iniName) 'General' 'sLocalSavePath' $saveRelPath
    }
    Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Camera' 'bDisableAutoVanityMode' '1'
    $prefsIni = Join-Path $script:ProfileRoot 'StarfieldPrefs.ini'
    foreach ($key in @('bSaveOnPause', 'bSaveOnTravel', 'bSaveOnWait', 'bSaveOnRest')) {
        Set-IniValue $prefsIni 'GamePlay' $key '0'
    }
    Set-IniValue $prefsIni 'Display' 'uiFrameGenerationTech' '0'

    # Copy pinned baseline fixture save into a per-run fixture folder.
    $seedFixture = $script:FixtureRoot
    $script:FixtureRoot = Join-Path $script:Run.path 'fixture'
    Copy-Tree (Join-Path $seedFixture 'saves') (Join-Path $script:FixtureRoot 'saves')
    Copy-Item -LiteralPath (Join-Path $seedFixture 'fixture.json') -Destination $script:FixtureRoot -Force
    [IO.Directory]::CreateDirectory((Join-Path $script:FixtureRoot 'settings-values')) | Out-Null

    # ==================== SESSION 1: PACKS ENABLED ====================
    Write-Host '=== Session 1: Launching Starfield with OSF Identity packs enabled ===' -ForegroundColor Cyan
    $identityLogPath = Join-Path $script:Run.logs 'OSF Identity.log'
    $null = Start-TestGame -RequiredTestMods @($testName)

    $game = Get-OwnedGame
    $loadedIdentity = @($game.Modules | Where-Object { $_.ModuleName -ieq 'OSF Identity.dll' })
    Assert-Test ($loadedIdentity.Count -eq 1) 'OSF Identity.dll is loaded in Starfield' $loadedIdentity
    $loadedHash = (Get-FileHash -LiteralPath $loadedIdentity[0].FileName -Algorithm SHA256).Hash
    Assert-Test ($loadedHash -ceq $builtDllHash) 'Loaded OSF Identity.dll matches freshly built binary SHA-256' @{ expected = $builtDllHash; actual = $loadedHash }

    $startupLog = Wait-Observed 'OSF Identity startup scan armed' { Read-SharedText $identityLogPath } {
        param($text) $text -and $text.Contains('[PackScanner] startup scan complete; overlay runtime armed')
    } 20

    Assert-Test (-not ($startupLog -match '\[(critical|error)\]')) 'No error or critical messages during startup' $null
    Assert-Test ($startupLog.Contains('[OverlayRuntime] startup apply complete: ready=1 awaitingAVM=6 failed=0')) 'Startup applied all 7 vanilla-valid presets cleanly (1 zero-AVM ready, 6 awaiting AVM, 0 failed)' $null
    Assert-Test ($startupLog.Contains("shadowed by alphabetically earlier pack='01-smoke-npc'")) 'Alphabetical pack conflict resolution shadowed 02-vanilla-json Sarah in favor of 01-smoke-npc' $null
    Assert-Test ($startupLog.Contains("value='Starfield_Hair+Beards_Z.esm' code='plugin_not_loaded'")) 'Missing-plugin preset in 04-missing-dep failed closed cleanly' $null
    Assert-Test ($startupLog.Contains("preset='000124B8.npc'") -and $startupLog.Contains("code='headpart_not_found'")) 'Modded-headpart preset 000124B8.npc failed closed cleanly' $null

    $applyMatches = [regex]::Matches($startupLog, '\[NPCPresetApplicator\] applied preset directly to base=(0x[0-9A-Fa-f]+) avmLayers=(\d+) runtimeFaceFlag=(true|false) faceNPC=0x[0-9A-Fa-f]+->0x[0-9A-Fa-f]+ formChangeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+) changeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+)')
    Assert-Test ($applyMatches.Count -eq 7) "Logged direct preset application for all 7 configured NPCs (actual=$($applyMatches.Count))" $null
    foreach ($m in $applyMatches) {
        $baseHex = $m.Groups[1].Value
        $fBefore = $m.Groups[4].Value
        $fAfter = $m.Groups[5].Value
        $cBefore = $m.Groups[6].Value
        $cAfter = $m.Groups[7].Value
        Assert-Test ($fBefore -eq $fAfter -and $cBefore -eq $cAfter) "Direct apply on $baseHex did not dirty formChangeFlags ($fBefore->$fAfter) or changeFlags ($cBefore->$cAfter)" $null
    }

    # Summon Sarah (plugin-owned + bold AVM), Andreja (Sarah composite), CharGen JSON (000143A0),
    # leveled Star Wars NPC Clone 1 (000124AD + bold AVM), and zero-AVM JSON NPC (00005638) in the baseline room.
    $null = Invoke-ConsoleCommand '00005986.moveto player'
    $null = Invoke-ConsoleCommand '000059A9.moveto player'
    $null = Invoke-ConsoleCommand 'player.placeatme 000143A0 1'
    $null = Invoke-ConsoleCommand 'player.placeatme 000124AD 1'
    $null = Invoke-ConsoleCommand 'player.placeatme 00005638 1'

    $afterSummonLog = Wait-Observed 'AVM compositing and actor refreshes complete for Sarah, Andreja, CharGen JSON (000143A0), and leveled Star Wars 15-AVM NPC (000124AD)' {
        Read-SharedText $identityLogPath
    } {
        param($text)
        $text -and
        $text.Contains('face-texture publication barrier cleared for base=0x00005983') -and
        $text.Contains('refreshed actor ref=0x00005986 base=0x00005983') -and
        $text.Contains('face-texture publication barrier cleared for base=0x000059A7') -and
        $text.Contains('refreshed actor ref=0x000059A9 base=0x000059A7') -and
        $text.Contains('face-texture publication barrier cleared for base=0x000143A0') -and
        ($text -match "leveled actor inherited preset: ref=0x[0-9A-Fa-f]+ configuredBase=0x000124AD runtimeBase=(0xFF[0-9A-Fa-f]+)") -and
        $text.Contains("face-texture publication barrier cleared for base=0x000124AD pack='03-starwars'") -and
        ($text -match "refreshed actor ref=0x[0-9A-Fa-f]+ base=0xFF[0-9A-Fa-f]+ pack='03-starwars'")
    } 60

    $leveledMatch = [regex]::Match($afterSummonLog, 'leveled actor inherited preset: ref=(0x[0-9A-Fa-f]+) configuredBase=0x000124AD runtimeBase=(0xFF[0-9A-Fa-f]+)')
    Assert-Test $leveledMatch.Success 'Leveled Star Wars NPC (0x000124AD) inherited preset onto dynamic FFxxxxxx runtime base and completed 15-layer AVM compositing via configured faceNPC' $null
    Assert-Test ($afterSummonLog -match 'submitted \d+ generated face-texture requests for base=0x000124AD layers=15 loadOrderIndex=0x0000') 'Leveled Star Wars NPC composited on plugin-owned configured base 0x000124AD (loadOrderIndex=0x0000)' $null

    Assert-Test (-not ($afterSummonLog -match '\[(critical|error)\]')) 'No error or critical messages during compositing and refresh' $null
    Assert-Test (-not $afterSummonLog.Contains('[NativeMainThreadQueue] DROP')) 'No native main-thread queue drops observed' $null

    $refreshMatches = [regex]::Matches($afterSummonLog, '\[OverlayRuntime\] refreshed actor ref=(0x[0-9A-Fa-f]+) base=(0x[0-9A-Fa-f]+) pack=''([^'']+)'' formChangeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+) changeFlags=(0x[0-9A-Fa-f]+)->(0x[0-9A-Fa-f]+)')
    Assert-Test ($refreshMatches.Count -ge 4) "Logged actor refreshes after AVM publication (actual=$($refreshMatches.Count))" $null
    foreach ($m in $refreshMatches) {
        $refHex = $m.Groups[1].Value
        $baseHex = $m.Groups[2].Value
        $fBefore = $m.Groups[4].Value
        $fAfter = $m.Groups[5].Value
        $cBefore = $m.Groups[6].Value
        $cAfter = $m.Groups[7].Value
        Assert-Test ($fBefore -eq $fAfter -and $cBefore -eq $cAfter) "RefreshAppearance on $refHex ($baseHex) did not dirty formChangeFlags ($fBefore->$fAfter) or changeFlags ($cBefore->$cAfter)" $null
    }

    Start-Sleep -Seconds 2
    $null = Save-Capture 'session1-packs-enabled'

    # Save cleanly in the small baseline test room while all actors are present, before teleporting to the Lodge.
    $saveName = 'osfidentitytest'
    $savedSfsPath = Join-Path $script:SaveRoot ($saveName + '.sfs')
    if (-not $SkipRevertCheck) {
        $null = Invoke-ConsoleCommand ('save ' + $saveName)
        $savedFile = Wait-Observed 'Session 1 test save written to disk' {
            if (Test-Path -LiteralPath $savedSfsPath) {
                $fi = Get-Item -LiteralPath $savedSfsPath
                @{ path = $fi.FullName; length = $fi.Length }
            }
        } { param($f) $null -ne $f -and $f.length -gt 0 } 30
        Start-Sleep -Milliseconds 600
        Assert-Test ((Get-Item -LiteralPath $savedSfsPath).Length -eq $savedFile.length) 'Session 1 save stabilized on disk' $savedFile
    }

    # Teleport to New Atlantis Lodge for natural indoor lighting and capture Sarah (plugin-owned + bold AVM)
    # alongside a second leveled Star Wars NPC clone (000124AD -> second FFxxxxxx, exercising the kReady fast-path).
    $initialState = Get-GameState
    $null = Invoke-ConsoleCommand 'coc CityNewAtlantisLodgeInt'
    $lodgeState = Wait-Observed 'New Atlantis Lodge interior loaded' { Get-GameState } {
        param($s) $s -and -not $s.snapshotStale -and $s.loaded -and $s.cellFormId -ne $initialState.cellFormId -and $s.menus.Count -eq 0
    } 45
    Start-Sleep -Seconds 2

    $inv = [Globalization.CultureInfo]::InvariantCulture
    $px = [double]$lodgeState.position.x
    $py = [double]$lodgeState.position.y
    $pz = [double]$lodgeState.position.z
    $floorZ = $pz.ToString('F3', $inv)

    function Place-ActorAt([string]$RefHex, [double]$X, [double]$Y, [double]$Yaw) {
        $null = Invoke-ConsoleCommand "prid $RefHex"
        $null = Invoke-ConsoleCommand ('setpos x ' + $X.ToString('F3', $inv))
        $null = Invoke-ConsoleCommand ('setpos y ' + $Y.ToString('F3', $inv))
        $null = Invoke-ConsoleCommand "setpos z $floorZ"
        $null = Invoke-ConsoleCommand ('setangle z ' + $Yaw.ToString('F0', $inv))
    }

    $null = Invoke-ConsoleCommand 'tai'
    $null = Invoke-ConsoleCommand '00005986.moveto player'
    $null = Invoke-ConsoleCommand ('player.setpos x ' + ($px - 1.25).ToString('F3', $inv))
    $null = Invoke-ConsoleCommand ('player.setpos y ' + ($py + 0.55).ToString('F3', $inv))
    $null = Invoke-ConsoleCommand "player.setpos z $floorZ"
    $null = Invoke-ConsoleCommand 'player.setangle z 90'
    Start-Sleep -Milliseconds 300
    $null = Invoke-ConsoleCommand 'player.placeatme 000124AD 1'

    $null = Invoke-ConsoleCommand ('player.setpos x ' + $px.ToString('F3', $inv))
    $null = Invoke-ConsoleCommand ('player.setpos y ' + $py.ToString('F3', $inv))
    $null = Invoke-ConsoleCommand "player.setpos z $floorZ"
    $null = Invoke-ConsoleCommand 'player.setangle x 0'
    $null = Invoke-ConsoleCommand 'player.setangle z 270'

    $afterLodgeLog = Wait-Observed 'Leveled Star Wars NPC Clone 2 refreshed via kReady fast-path in Lodge' {
        Read-SharedText $identityLogPath
    } {
        param($text)
        $text -and
        ([regex]::Matches($text, 'leveled actor inherited preset: ref=0x[0-9A-Fa-f]+ configuredBase=0x000124AD').Count -ge 2) -and
        ([regex]::Matches($text, "refreshed actor ref=0x[0-9A-Fa-f]+ base=0xFF[0-9A-Fa-f]+ pack='03-starwars'").Count -ge 2)
    } 30

    $compositeCount124AD = [regex]::Matches($afterLodgeLog, 'submitted \d+ generated face-texture requests for base=0x000124AD').Count
    Assert-Test ($compositeCount124AD -eq 1) "Configured leveled template 0x000124AD composited exactly once across 2 clones (actual=$compositeCount124AD)" $null
    Assert-Test (-not ($afterLodgeLog -match '\[(critical|error)\]')) 'No error or critical messages after Lodge Clone 2 fast-path' $null

    Place-ActorAt '00005986' ($px - 1.25) ($py + 0.05) 90
    Start-Sleep -Seconds 2
    $null = Save-Capture 'session1-avm-closeup'

    Copy-Item -LiteralPath $identityLogPath -Destination (Join-Path $script:Run.path 'OSF-Identity-session1.log') -Force
    Stop-TestGame

    # ==================== SESSION 2: PACKS REMOVED, LOAD SESSION 1 SAVE ====================
    if (-not $SkipRevertCheck) {
        Write-Host '=== Session 2: Removing packs and loading Session 1 save ===' -ForegroundColor Cyan

        # Remove packs from the disposable mod.
        Remove-Item -LiteralPath $packsRoot -Recurse -Force

        # Promote Session 1 save into the per-run fixture folder so Auto Load loads it cleanly.
        $fixtureSavesDir = Join-Path $script:FixtureRoot 'saves'
        foreach ($old in Get-ChildItem -LiteralPath $fixtureSavesDir -File) {
            Remove-Item -LiteralPath $old.FullName -Force
        }
        $session1SaveFiles = @(Get-ChildItem -LiteralPath $script:SaveRoot -File | Where-Object { $_.BaseName -eq $saveName -or $_.Name.StartsWith($saveName + '.sfs.') })
        $fixtureEntries = @()
        foreach ($sf in $session1SaveFiles) {
            $dest = Join-Path $fixtureSavesDir $sf.Name
            Copy-Item -LiteralPath $sf.FullName -Destination $dest -Force
            $fixtureEntries += @{ name = $sf.Name; sha256 = (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash }
        }
        Write-JsonFile (Join-Path $script:FixtureRoot 'fixture.json') @{
            sourceSave = $savedSfsPath
            sourceProfile = $script:Config.TestProfile
            validated = $false
            files = $fixtureEntries
        }

        $null = Start-TestGame -RequiredTestMods @($testName)

        $session2Log = Wait-Observed 'OSF Identity reports no valid assignments with packs removed' {
            Read-SharedText $identityLogPath
        } {
            param($text) $text -and $text.Contains('[PackScanner] startup scan found no valid assignments')
        } 20

        Assert-Test (-not ($session2Log -match '\[(critical|error)\]')) 'No error or critical messages in Session 2 (packs removed)' $null

        Start-Sleep -Seconds 3
        $null = Save-Capture 'session2-packs-removed'

        Copy-Item -LiteralPath $identityLogPath -Destination (Join-Path $script:Run.path 'OSF-Identity-session2.log') -Force
        Stop-TestGame
    }

    $outcome = 'passed'
    $message = 'Automated Starfield runtime verification passed (Session 1 apply/AVM/refresh/save + Session 2 pack removal).'
    $exitCode = 0
} catch {
    $message = $_.Exception.Message
    if ($message.StartsWith('[failed]')) { $outcome = 'failed'; $exitCode = 1 }
    Write-Warning $_.ScriptStackTrace
    try { if ($script:Session) { $null = Save-Capture 'failure' } } catch { Write-Warning "Failure capture unavailable: $_" }
} finally {
    try { if ($script:Session) { Stop-TestGame } } catch { $message += "; cleanup: $_"; $outcome = 'blocked'; $exitCode = 2 }
    if ($script:SaveRoot -and $script:Run -and (Test-Path -LiteralPath (Join-Path $script:SaveRoot '.osf-test-harness.json'))) {
        try { Remove-Item -LiteralPath $script:SaveRoot -Recurse -Force } catch { Write-Warning "Save cleanup skipped: $_" }
    }
    if ($script:Run) { Finish-RunArtifacts $outcome $message }
    if ($lock) { $lock.Dispose() }
}

exit $exitCode
