# No smoke fixtures, high-contrast edits or fallback packs in this session.
$portraitTargets = [ordered]@{
    '000124A4' = 'Vel-Sartha'
    '000124B8' = 'Garm-Bel-Iblis'
    '000124AD' = 'Ardus-Kaine'
    '0029A8EB' = 'Davits-Draven'
}
$portraitPack = 'starwars-test'
$portraitExtension = '.npc'
$portraitExtensions = @{}
$portraitRefs = @{}
$portraitChargen = @()
$portraitData = @()

# A private folder holding one pack: presets\<FormID>.json (or .ref) for Starfield.esm NPCs,
# optional chargen\ presets staged into SFSE\Plugins\Chargen\Presets\, and
# data\ with the plugins, archives and loose meshes or textures those presets require.
function Initialize-PackPortraits([string]$Folder) {
    $root = (Resolve-Path -LiteralPath $Folder).Path
    $script:portraitPack = 'portrait-pack'
    $script:portraitExtension = '.json'
    $script:portraitExtensions = @{}
    $script:portraitRefs = @{}
    $script:portraitChargen = @()
    $names = @{}
    $catalog = Join-Path $repoRoot 'tools\pack-maker\catalog.json'
    if (Test-Path -LiteralPath $catalog) {
        foreach ($npc in (Read-JsonFile $catalog).npcs) {
            if ($npc.p -eq 'Starfield.esm') { $names[$npc.id] = $npc.e }
        }
    }
    $script:portraitTargets = [ordered]@{}
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root 'presets') -File | Sort-Object Name) {
        if ($file.Name -cnotmatch '^00[0-9A-F]{6}\.(json|ref)$') { throw "[blocked] Unexpected preset name: $($file.Name)" }
        $id = $file.BaseName
        $portraitTargets[$id] = if ($names[$id] -match '^\w+$') { $names[$id] } else { $id }
        $portraitExtensions[$id] = $file.Extension
        if ($file.Extension -ceq '.ref') {
            $refText = ([IO.File]::ReadAllText($file.FullName, [Text.Encoding]::UTF8)).Trim().Replace('\', '/')
            if (-not $refText) { throw "[blocked] Empty reference file: $($file.Name)" }
            $portraitRefs[$id] = $refText
        }
    }
    if ($portraitTargets.Count -notin 1..16) { throw '[blocked] Pack portraits need 1 to 16 presets.' }
    $chargen = Join-Path $root 'chargen'
    if (Test-Path -LiteralPath $chargen) {
        $script:portraitChargen = @(foreach ($file in Get-ChildItem -LiteralPath $chargen -Recurse -File | Sort-Object FullName) {
            $relative = [IO.Path]::GetRelativePath($chargen, $file.FullName)
            if ($file.Extension.ToLowerInvariant() -notin '.json','.npc') {
                throw "[blocked] Unexpected chargen preset file: $relative"
            }
            @{source=$file.FullName; relative=$relative; sha256=(Get-FileHash -LiteralPath $file.FullName).Hash}
        })
    }
    $data = Join-Path $root 'data'
    if (Test-Path -LiteralPath $data) {
        $script:portraitData = @(foreach ($file in Get-ChildItem -LiteralPath $data -Recurse -File) {
            $relative = [IO.Path]::GetRelativePath($data, $file.FullName)
            # Never stage another SFSE plugin or script with the pack.
            if ($relative -notmatch '^([^\\]+\.(esm|ba2)|(meshes|textures)\\.+\.(txt|nif|mesh|morph|dds))$') {
                throw "[blocked] Unexpected dependency file: $relative"
            }
            @{source=$file.FullName; relative=$relative; sha256=(Get-FileHash -LiteralPath $file.FullName).Hash}
        })
    }
}

# Both sessions use the same dependencies, so only the preset changes between them.
function Add-PortraitDependencies {
    $plugins = Join-Path $script:ProfileRoot 'plugins.txt'
    foreach ($file in $portraitData) {
        $dest = Assert-ChildPath $stagedModDir (Join-Path $stagedModDir $file.relative)
        $null = [IO.Directory]::CreateDirectory((Split-Path $dest -Parent))
        [IO.File]::Copy($file.source, $dest, $false)
        Assert-Test ((Get-FileHash -LiteralPath $dest).Hash -ceq $file.sha256) "Verified private $($file.relative)"
        if ($file.relative -notlike '*.esm') { continue }
        if ((Test-Path -LiteralPath $plugins) -and (Select-String -LiteralPath $plugins -SimpleMatch $file.relative -Quiet)) {
            throw "[blocked] $($file.relative) is already listed in the source profile."
        }
        [IO.File]::AppendAllText($plugins, "`r`n*$($file.relative)`r`n")
    }
    Write-JsonFile (Join-Path $script:Run.path 'dependencies.json') @($portraitData)
}

function Copy-IdentityPortraits([string]$Root) {
    if ($PackPortraits) {
        $dest = Join-Path $Root "$portraitPack\Starfield.esm"
        $null = [IO.Directory]::CreateDirectory($dest)
        foreach ($id in $portraitTargets.Keys) {
            $ext = if ($portraitExtensions.ContainsKey($id)) { $portraitExtensions[$id] } else { $portraitExtension }
            [IO.File]::Copy((Join-Path $PackPortraits "presets\$id$ext"), (Join-Path $dest "$id$ext"))
        }
        if ($portraitChargen.Count) {
            $cgRoot = Join-Path $script:Run.path 'chargen'
            $null = [IO.Directory]::CreateDirectory($cgRoot)
            foreach ($file in $portraitChargen) {
                $cgDest = Assert-ChildPath $cgRoot (Join-Path $cgRoot $file.relative)
                $null = [IO.Directory]::CreateDirectory((Split-Path $cgDest -Parent))
                [IO.File]::Copy($file.source, $cgDest, $false)
                Assert-Test ((Get-FileHash -LiteralPath $cgDest).Hash -ceq $file.sha256) "Verified chargen $($file.relative)"
            }
        }
        return
    }
    $relative = 'starwars-test\Starfield.esm'
    $src = Join-Path $script:ModRoot "OSF Identity - Star Wars Test\SFSE\Plugins\OSFIdentity\Packs\$relative"
    $dest = Join-Path $Root $relative
    $null = [IO.Directory]::CreateDirectory($dest)
    foreach ($id in $portraitTargets.Keys) {
        $file = Join-Path $src "$id.npc"
        $expected = if ($id -eq '000124B8') {
            # Vanilla ponytail and moustache in place of the three missing custom head parts.
            '0571732E1B3118FAF6C64F6016F66F5DA9E10DB0435F5160A0242B0C17DC4B37'
        } else {
            (Get-FileHash -LiteralPath (Join-Path $repoRoot "fixtures\osf-identity\Packs\$relative\$id.npc")).Hash
        }
        [IO.File]::Copy($file, (Join-Path $dest "$id.npc"))
        Assert-Test ((Get-FileHash -LiteralPath (Join-Path $dest "$id.npc")).Hash -ceq $expected) "Verified $id $($portraitTargets[$id])" $expected
    }
    if ($DavitsSkinControl) {
        # Only change the private copy. Vanilla Daniel Blake uses this entry at 50/128.
        $path = Join-Path $dest '0029A8EB.npc'
        $preset = Read-JsonFile $path
        $derm = @($preset.PostBlendFaceCustomization.LayersA | Where-Object Name -eq 'Dermaesthetic')
        Assert-Test ($derm.Count -eq 1 -and $derm[0].Value.Value -ceq 'African_Female_yo1_Sk6' -and
            $derm[0].Intensity -eq 21/128) 'Verified the original Davits skin detail'
        if ($DavitsSkinControl -eq 'Blake') {
            $derm[0].Value.Value = 'European_Male_Md2_Sk3'
            $derm[0].Intensity = 50/128
        } else {
            foreach ($layer in $preset.PostBlendFaceCustomization.LayersA) {
                if ($layer.Name -notin 'ComplexionMask2','Lipstick1') { continue }
                $layer.Intensity = 1.0
                # Distinct channels so byte reversal turns cyan into warm white and fails both checks.
                $layer.ModulationValue = @{ Value=''; CustomColorValue=@{Red=0;Green=240;Blue=250;Rough=255} }
            }
        }
        Write-JsonFile $path $preset
        $script:Run.davitsSkinControl = $DavitsSkinControl
    }
}

function Find-IdentityPortrait([string]$Text, [string]$Id) {
    # A leveled spawn refreshes a generated base. Pair it with the exact
    # configured template and reference before moving the actor.
    $pattern = "refreshed actor ref=0x(FF[0-9A-F]{6}) base=0x([0-9A-F]{8}) pack='$portraitPack'"
    foreach ($m in [regex]::Matches($Text, $pattern)) {
        $actor = $m.Groups[1].Value
        $base = $m.Groups[2].Value
        if (!$Text.Contains("queued face material ref=0x$actor configuredBase=0x$Id ")) { continue }
        if ($base -eq $Id -or $Text.Contains("leveled actor inherited preset: ref=0x$actor configuredBase=0x$Id runtimeBase=0x$base")) {
            return @{ref=$actor; base=$base; template=$Id}
        }
    }
}

function Read-PortraitActor([string]$Id) {
    $snapshot = Read-IdentitySnapshot 0x29A8EB ([string[]]@($portraitTargets.Keys))
    $keys = @($snapshot.actors.Keys | Where-Object { $_ -like "$Id/*" })
    if ($keys.Count -gt 1) { throw "[blocked] Ambiguous portrait target $Id" }
    if (!$keys.Count) { return }
    $sample = $snapshot.actors[$keys[0]]
    if ($sample.loaded -and $keys[0] -ceq ('{0}/{1:X8}' -f $Id,$sample.ref) -and
        ('{0:X8}' -f $sample.ref) -cmatch '^FF[0-9A-F]{6}$') { return $sample }
}

function Invoke-PortraitSession([string]$Phase) {
    $active = $Phase -eq 'active'
    if ($active) { Set-IdentityPayload active }
    Start-IdentitySession $Phase $active
    $log = Join-Path $script:Run.logs 'OSF Identity.log'
    if ($active) {
        $startup = Wait-Observed 'Portrait pack scanned' { Read-SharedText $log } {
            param($s) $s -and $s.Contains('startup scan complete; overlay runtime armed')
        } 20
        Assert-IdentityLog $startup
        if (!$ReleasePackage) {
            foreach ($id in $portraitTargets.Keys) {
                $ext = if ($portraitExtensions.ContainsKey($id)) { $portraitExtensions[$id] } else { $portraitExtension }
                $expectedPreset = if ($portraitRefs.ContainsKey($id)) { "$portraitPack\Starfield.esm\$id.ref -> $($portraitRefs[$id])" } else { "$portraitPack\Starfield.esm\$id$ext" }
                Assert-Test ($startup.Contains("preset winner: base=0x$id target Starfield.esm:$id pack='$portraitPack' preset='$expectedPreset'") -or
                    $startup.Contains("preset winner: base=0x$id target Starfield.esm:$id pack='$portraitPack' preset='$id$ext'")) "Selected $id"
            }
        }
        if ($PackPortraits) {
            $n = $portraitTargets.Count
            Assert-Test (!$startup.Contains('[PackScanner] preset rejected')) 'No preset was rejected'
            Assert-Test ($startup.Contains("preset selection overview: $n valid, $n winning, 0 shadowed")) "Selected all $n presets"
        }
    }
    if ($LodgePortraits) {
        $null = Invoke-ConsoleCommand 'coc CityNewAtlantisLodgeInt'
        $null = Wait-Observed "Loaded $Phase Lodge interior" { Get-GameState } {
            param($s) $s -and !$s.snapshotStale -and $s.loaded -and $s.cellFormId -eq 0x6BB29 -and $s.menus.Count -eq 0
        } 45
        Start-Sleep -Seconds 3
        # Step away from the dark paneling toward the stairwell lamp.
        foreach ($cmd in 'player.setpos x 9.950','player.setpos y -85.287','player.setpos z 0.009') {
            $null = Invoke-ConsoleCommand $cmd
        }
    }
    # Match the camera in both sessions. Inspect pose differences in the PNGs.
    foreach ($cmd in 'tai','cgf "Game.ForceFirstPerson"','player.setangle x 0','player.setangle z 0','tm') {
        $null = Invoke-ConsoleCommand $cmd
    }
    Start-Sleep -Seconds 1
    $state = Get-GameState
    if ($LodgePortraits) {
        Assert-Test ($state.cellFormId -eq 0x6BB29 -and !$state.snapshotStale -and $state.loaded) "Verified $Phase Lodge camera cell"
    }
    $pos = $state.position
    $inv = [Globalization.CultureInfo]::InvariantCulture
    $rows = @{}
    $record = @{session=$script:Capture; actors=$rows; cell=$state.cellFormId; position=$pos}
    foreach ($id in $portraitTargets.Keys) {
        $name = $portraitTargets[$id]
        if (Read-PortraitActor $id) { throw "[blocked] Unexpected existing actor for $id" }
        if ($active) { $before = Read-SharedText $log }
        $null = Invoke-ConsoleCommand "player.placeatme $id 1 1"
        $actor = Wait-Observed "Loaded $Phase $name" { Read-PortraitActor $id } { param($sample) $null -ne $sample } 25
        $ref = '{0:X8}' -f $actor.ref
        $base = '{0:X8}' -f $actor.base
        if ($active -and $ReleasePackage) {
            # Release omits per-actor debug traces. Verify the same new reference
            # externally and score the actual capture against the staged file.
            $null = Wait-Observed "Generated face for $name" { Read-PortraitActor $id } {
                param($s) $s -and $s.ref -eq $actor.ref -and $s.base -eq $actor.base -and $s.appearance.generatedFace
            } 25
        } elseif ($active) {
            $null = Wait-Observed "Fresh actor and completed textures for $name" {
                $text = Read-SharedText $log
                Assert-IdentityLog $text
                if ($text.StartsWith($before) -and $text.Contains("face-texture publication barrier cleared for base=0x$id pack='$portraitPack'")) {
                    Find-IdentityPortrait $text.Substring($before.Length) $id
                }
            } { param($sample) $sample -and $sample.ref -ceq $ref -and $sample.base -ceq $base } 25
        }
        $row = @{ref=$ref; base=$base; template=$id}
        $null = Invoke-ConsoleCommand "$ref.setangle z 180"
        $null = Invoke-ConsoleCommand "$ref.setpos x $(([double]$pos.x).ToString('F3',$inv))"
        $null = Invoke-ConsoleCommand "$ref.setpos y $(([double]$pos.y+0.72).ToString('F3',$inv))"
        $null = Invoke-ConsoleCommand "$ref.setpos z $(([double]$pos.z).ToString('F3',$inv))"
        Start-Sleep -Milliseconds 2200
        $row.observed = Read-PortraitActor $id
        $row.front = Save-Capture "$Phase-$name"
        if ($DavitsSkinControl -and $id -eq '0029A8EB') {
            if ($DavitsSkinControl -eq 'Blake') {
                $derm = @($row.observed.appearance.layers | Where-Object category -eq 'Dermaesthetic')
                Assert-Test ($derm.Count -eq 1 -and $derm[0].name -ceq 'European_Male_Md2_Sk3' -and
                    $derm[0].intensity -eq 50) 'Observed Daniel Blake skin detail on Davits'
            } else {
                $cyan = @($row.observed.appearance.layers | Where-Object {
                    $_.category -in 'ComplexionMask2','Lipstick1' -and $_.intensity -eq 128 -and
                    ($_.color -join ',') -eq '255,250,240,0'
                })
                Assert-Test ($cyan.Count -eq 2) 'Observed cyan stubble and lip layer values'
            }
            $row.repeat = Save-Capture 'control-repeat'
        }
        $null = Invoke-ConsoleCommand "$ref.setangle z 210"
        Start-Sleep -Milliseconds 850
        $row.angle = Save-Capture "$Phase-$name-angle"
        $again = Read-PortraitActor $id
        Assert-Test ($row.observed -and $again -and $row.observed.ref -eq $actor.ref -and
            ($again | ConvertTo-Json -Depth 20 -Compress) -ceq ($row.observed | ConvertTo-Json -Depth 20 -Compress)) "Stable $Phase $name appearance"
        $rows[$name] = $row
        Write-JsonFile (Join-Path $snapshotDir "$Phase-portraits.json") $record
        $null = Invoke-ConsoleCommand "$ref.disable"
    }
    if ($active) {
        Assert-IdentityLog (Read-SharedText $log)
        Copy-Item -LiteralPath $log -Destination (Join-Path $script:Run.path 'portraits.log')
        $script:Run.portraits = $rows
    }
    Stop-TestGame
}

function Measure-IdentityTint([string]$Path) {
    # Only for the bright, fixed-camera Davits fixture. Sample the lower
    # face, allowing some horizontal movement. Exclude the jacket and sky.
    Add-Type -AssemblyName System.Drawing
    $shot = [Drawing.Bitmap]::new($Path)
    try {
        $samples = $cyan = 0
        for ($y = [int]($shot.Height * .33); $y -lt $shot.Height * .49; $y += 3) {
            for ($x = [int]($shot.Width * .41); $x -lt $shot.Width * .59; $x += 3) {
                $color = $shot.GetPixel($x,$y)
                if ([math]::Min([int]$color.G,[int]$color.B) - [int]$color.R -gt 12) { $cyan++ }
                $samples++
            }
        }
        return @{samples=$samples; cyan=$cyan; fraction=$cyan / $samples}
    } finally { $shot.Dispose() }
}

function Invoke-IdentityPortraits {
    Set-IniValue $prefsIni 'Display' 'bDynamicResolutionEnabled' '0'
    if (!$DavitsSkinControl) { Invoke-PortraitSession baseline }
    Invoke-PortraitSession active
    if ($DavitsSkinControl -eq 'Tint') {
        $script:Run.tintPixels = @{}
        foreach ($name in 'active-Davits-Draven','control-repeat') {
            $sample = Measure-IdentityTint (Join-Path $script:Run.path "$name.png")
            $script:Run.tintPixels[$name] = $sample
            Assert-Test ($sample.fraction -ge .005) "Rendered cyan tint in $name" $sample
        }
    }
    if ($DavitsSkinControl) { return }
    $json = & python -B (Join-Path $script:Run.path 'runtime\portraits.py') $script:Run.path
    $code = $LASTEXITCODE
    if (!$json -or $code -notin 0,1) { throw '[blocked] Incomplete portrait comparison.' }
    $comparison = $json -join [Environment]::NewLine | ConvertFrom-Json -AsHashtable
    Write-JsonFile (Join-Path $script:Run.path 'portrait-comparison.json') $comparison
    Assert-Test ($code -eq 0) 'Live faces matched the preset values' $comparison
}
