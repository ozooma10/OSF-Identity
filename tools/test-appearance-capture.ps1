#requires -Version 7.2
<#
.SYNOPSIS
    Start a disposable Starfield session for before/after appearance screenshots.
.DESCRIPTION
    Builds a temporary MO2 profile holding only the appearance mods enabled in the
    source profile, loads the OSF Test Harness's pinned disposable save, and leaves
    the owned game running in the background. The appearance pack is the only
    difference between the two looks. Stage and capture from the harness folder:

        .\Test-Starfield.ps1 -Action Command -ConsoleCommand '...'
        .\Test-Starfield.ps1 -Action Capture -CaptureName andreja-before
        .\Test-Starfield.ps1 -Action Stop

    Submit this script through OSF Test Harness\Submit-StarfieldTest.ps1. It never
    writes to the source profile, real saves, or Identity's manager.json.
.EXAMPLE
    pwsh -NoProfile -File tools/test-appearance-capture.ps1 -Look Before -Preflight
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Before', 'After')][string]$Look,
    [string]$Pack = 'Lovely_Companions_OSF_Identity_Distribution',
    [string]$Harness = (Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'OSF Test Harness'),
    [switch]$Preflight
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $Harness 'scripts/Common.ps1')
. (Join-Path $Harness 'scripts/Environment.ps1')
. (Join-Path $Harness 'scripts/Reports.ps1')

# Identity plus everything that changes how a person looks. Both looks load all of
# these, so the images differ by the preset and not by textures or hair mods.
$appearanceMods = @(
    'OSF Identity', $Pack, 'Lovely Companions - All In One',
    'Female Eyelashes HD', 'Pekoe Brows', "Peko's 2K Make up Texture", 'Deluxe makeup. Eyeliner replacer',
    'SavrenX Hair', 'More Hair Colors', 'Subtle Moles and Freckles', "Luxor's Lip Wrinkles HD", 'Fancy Teeth',
    'IRIS - Photorealistic Eyes Overhaul', '4K Face and Wet skin', 'Starfield Hair and Beards',
    'ELEGANT - Hair Collection', 'Undelayed Launching (Skip Intro Screens)', 'Address Library for SFSE Plugins',
    'Trainwreck - A Crash Logger'
)
$testMods = @($script:HarnessModName, $script:AutoLoadModName)

$sourceProfile = Join-Path $script:Config.MO2 'profiles/Default'
$sourceLines = @(Get-Content -LiteralPath (Join-Path $sourceProfile 'modlist.txt'))
$missing = @($appearanceMods | Where-Object { ('+' + $_) -notin $sourceLines })
$missing += @($testMods | Where-Object { -not (Test-Path -LiteralPath (Join-Path $script:ModRoot $_) -PathType Container) })

# Keep the source profile's priority order; everything else stays disabled.
$modLines = @($testMods | ForEach-Object { '+' + $_ }) + @($sourceLines | Where-Object { $_.TrimStart('+', '-') -notin $testMods } | ForEach-Object {
    if (-not $_.StartsWith('+')) { $_ }
    else {
        $name = $_.Substring(1)
        if ($name -in $appearanceMods -and ($name -ne $Pack -or $Look -eq 'After')) { $_ } else { '-' + $name }
    }
})
$dataRoots = @(Join-Path $script:Config.Game 'Data') + @($appearanceMods | ForEach-Object { Join-Path $script:ModRoot $_ })
function Select-AvailablePlugins([string]$ListName) {
    $path = Join-Path $sourceProfile $ListName
    if (-not (Test-Path -LiteralPath $path)) { return @() }
    @(Get-Content -LiteralPath $path | Where-Object {
        $plugin = $_.TrimStart('*').Trim()
        $_.StartsWith('#') -or ($plugin -and @($dataRoots | Where-Object { Test-Path -LiteralPath (Join-Path $_ $plugin) }).Count)
    })
}
$pluginLists = @{}
foreach ($list in 'plugins.txt', 'loadorder.txt') { $pluginLists[$list] = @(Select-AvailablePlugins $list) }

if ($Preflight) {
    @{
        look = $Look; missing = $missing
        enabledMods = @($modLines | Where-Object { $_.StartsWith('+') })
        plugins = $pluginLists['plugins.txt']
        gameRunning = [bool]@(Get-GameProcess).Count
        mo2Running = [bool](Get-Process ModOrganizer -ErrorAction SilentlyContinue)
    } | ConvertTo-Json -Depth 4
    exit $(if ($missing.Count) { 2 } else { 0 })
}

$lock = $null; $outcome = 'blocked'; $message = 'Preparation did not complete.'; $code = 2
try {
    if ($missing.Count) { throw "[blocked] Missing or disabled mods: $($missing -join ', ')" }
    $lock = [IO.File]::Open((Join-Path $script:StateRoot 'runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    if (@(Get-GameProcess).Count) { throw '[blocked] Close Starfield before starting a capture session.' }
    if (Get-Process ModOrganizer -ErrorAction SilentlyContinue) { throw '[blocked] Close Mod Organizer 2 before starting a capture session.' }

    $null = Start-RunArtifacts "IdentityCapture$Look"
    $script:Config.TestProfile = "OSF Identity $($script:Run.id)"
    $script:ProfileRoot = Join-Path $script:Config.MO2 "profiles/$($script:Config.TestProfile)"
    $outputName = "$($script:Config.TestProfile) - Output"
    $script:SaveRoot = Assert-ChildPath (Join-Path $script:GameDocuments 'OSFTestingFixture') (Join-Path $script:GameDocuments "OSFTestingFixture/$($script:Run.id)")
    if (Test-Path -LiteralPath $script:SaveRoot) { throw '[blocked] Run save directory already exists.' }
    Write-JsonFile (Join-Path $script:SaveRoot '.osf-test-harness.json') @{ harnessRoot = $script:HarnessRoot }
    $script:Run.saveDirectory = $script:SaveRoot

    New-TemporaryMO2Directory profiles $script:ProfileRoot
    New-TemporaryMO2Directory mods (Join-Path $script:ModRoot $outputName)
    Get-ChildItem -LiteralPath $sourceProfile -File | Where-Object Name -NotMatch '\.bak' | Copy-Item -Destination $script:ProfileRoot -Force
    Write-JsonFile (Join-Path $script:ProfileRoot '.osf-test-harness.json') @{ harnessRoot = $script:HarnessRoot; sourceProfile = 'Default' }
    $utf8 = [Text.UTF8Encoding]::new($false)
    [IO.File]::WriteAllLines((Join-Path $script:ProfileRoot 'modlist.txt'), [string[]](@('+' + $outputName) + $modLines), $utf8)
    foreach ($list in $pluginLists.Keys) { [IO.File]::WriteAllLines((Join-Path $script:ProfileRoot $list), [string[]]$pluginLists[$list], $utf8) }

    $settings = Join-Path $script:ProfileRoot 'settings.ini'
    Set-IniValue $settings 'General' 'LocalSaves' 'false'
    Set-IniValue $settings 'General' 'LocalSettings' 'true'
    Set-IniValue $settings 'custom_overwrites' ($script:Config.Executable.Replace(' ', '%20')) $outputName
    $savePath = [IO.Path]::GetRelativePath($script:GameDocuments, $script:SaveRoot) + '\'
    foreach ($ini in 'Starfield.ini', 'StarfieldCustom.ini') { Set-IniValue (Join-Path $script:ProfileRoot $ini) 'General' 'sLocalSavePath' $savePath }
    Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Archive' 'bInvalidateOlderFiles' '1'
    Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Archive' 'sResourceDataDirsFinal' ''
    foreach ($key in 'bSaveOnPause', 'bSaveOnTravel', 'bSaveOnWait', 'bSaveOnRest') { Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldPrefs.ini') 'GamePlay' $key '0' }

    $state = Start-TestGame -RequiredTestMods $testMods
    Write-Host "Ready: look=$Look cell=$($state.cellFormId) run=$($script:Run.path)"
    $outcome = 'passed'; $message = "Owned $Look session ready for staging."; $code = 0
} catch {
    $message = $_.Exception.Message
    Write-Warning $message
    try { if ($script:Run -and (Get-OwnedGame)) { Stop-TestGame } } catch { $message += " Cleanup: $($_.Exception.Message)" }
} finally {
    if ($script:Run) { Finish-RunArtifacts $outcome $message }
    if ($lock) { $lock.Dispose() }
}
exit $code
