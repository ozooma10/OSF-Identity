[CmdletBinding()]
param([switch]$Recovery)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path

$modsPath = $env:XSE_SF_MODS_PATH
$gamePath = $env:XSE_SF_GAME_PATH
Push-Location $repoRoot
try {
    # CommonLibSF installs automatically after a build. Keep debug verification private.
    $env:XSE_SF_MODS_PATH = Join-Path $repoRoot 'build\verify-mods'
    $env:XSE_SF_GAME_PATH = $null
    # -y installs missing xmake packages without prompting, so the same script
    # drives an interactive shell and unattended CI identically.
    & xmake f -m debug -y --test_fixtures=n --recovery_tests=n
    if ($LASTEXITCODE -ne 0) { throw "xmake configure failed with exit code $LASTEXITCODE" }

    foreach ($target in @(
        'OSF Identity',
        'OSFIdentityObserver',
        'OSFIdentityMenuLoad',
        'OSFPortraitProbe',
        'npc-appearance-config-tests',
        'npc-appearance-preset-tests',
        'identity-manager-tests',
        'identity-portrait-tests'
    )) {
        & xmake build $target
        if ($LASTEXITCODE -ne 0) {
            throw "xmake build failed for '$target' with exit code $LASTEXITCODE"
        }
    }

    $configTests = Join-Path $repoRoot 'build\windows\x64\debug\npc-appearance-config-tests.exe'
    $presetTests = Join-Path $repoRoot 'build\windows\x64\debug\npc-appearance-preset-tests.exe'
    $managerTests = Join-Path $repoRoot 'build\windows\x64\debug\identity-manager-tests.exe'
    $portraitTests = Join-Path $repoRoot 'build\windows\x64\debug\identity-portrait-tests.exe'
    foreach ($test in @($configTests, $presetTests, $managerTests, $portraitTests)) {
        if (-not (Test-Path -LiteralPath $test)) { throw "Missing test executable: $test" }
        & $test
        if ($LASTEXITCODE -ne 0) { throw "Test failed with exit code ${LASTEXITCODE}: $test" }
    }

    foreach ($swf in 'OSFIdentityManagerMenu.swf', 'OSFIdentityManagerMenu_LRG.swf') {
        $swfPath = Join-Path $repoRoot "build\windows\x64\debug\$swf"
        if (-not (Test-Path -LiteralPath $swfPath -PathType Leaf)) {
            throw "Missing built Scaleform menu SWF: $swfPath"
        }
    }

    & python -m unittest tools.tests.npc_appearance_fixture_check_tests tools.tests.runtime_compare_tests tools.tests.runtime_runner_tests tools.tests.performance_tests tools.tests.city_frame_tests tools.tests.pack_maker_tests
    if ($LASTEXITCODE -ne 0) { throw "Python validation tests failed with exit code $LASTEXITCODE" }

    & dotnet run --project .\tools\pack-maker-app\tests -c Release
    if ($LASTEXITCODE -ne 0) { throw "Pack Maker app tests failed with exit code $LASTEXITCODE" }

    & python .\tools\re\npc_appearance_fixture_check.py
    if ($LASTEXITCODE -ne 0) { throw "Fixture provenance gate failed with exit code $LASTEXITCODE" }

    $resolverSourcePath = Join-Path $repoRoot 'src\Config\Resolver.cpp'
    $resolverTargetLookup = Select-String -LiteralPath $resolverSourcePath -SimpleMatch -Pattern 'GetFormEditorID'
    if ($resolverTargetLookup) {
        throw "Preset NPCFormEditorID returned to target equality at ${resolverSourcePath}:$($resolverTargetLookup[0].LineNumber)"
    }
    Write-Host '[verify] preset NPCFormEditorID is not used for target equality' -ForegroundColor Green

    if (Test-Path -LiteralPath (Join-Path $repoRoot '.git')) {
        & git diff --check
        if ($LASTEXITCODE -ne 0) { throw "git diff --check failed with exit code $LASTEXITCODE" }
    }

    $verified = @{}
    foreach ($dll in 'OSF Identity.dll','OSFIdentityObserver.dll','OSFIdentityMenuLoad.dll','OSFPortraitProbe.dll','OSFIdentityManagerMenu.swf','OSFIdentityManagerMenu_LRG.swf') {
        $verified[$dll] = (Get-FileHash -LiteralPath (Join-Path $repoRoot "build\windows\x64\debug\$dll")).Hash
    }
    if ($Recovery) {
        $env:XSE_SF_MODS_PATH = Join-Path $repoRoot 'build\verify-recovery-mods'
        try {
            & xmake f -m debug -y --test_fixtures=n --recovery_tests=y
            if ($LASTEXITCODE) { throw 'Could not configure the recovery build' }
            & xmake build 'OSF Identity'
            if ($LASTEXITCODE) { throw 'Could not build the recovery DLL' }
            $verified['recovery'] = (Get-FileHash -LiteralPath 'build\recovery\OSF Identity.dll').Hash
            $staged = Join-Path $env:XSE_SF_MODS_PATH 'OSF Identity\SFSE\Plugins\OSF Identity.dll'
            if ((Get-FileHash -LiteralPath $staged).Hash -cne $verified.recovery) { throw 'Recovery install mismatch' }
        } finally {
            & xmake f -m debug -y --test_fixtures=n --recovery_tests=n
            if ($LASTEXITCODE) { throw 'Could not restore normal debug configuration' }
        }
    }
    $verified | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $repoRoot 'build\verified-debug.json')
    Write-Host '[verify] all OSF Identity checks passed' -ForegroundColor Green
}
finally {
    $env:XSE_SF_MODS_PATH = $modsPath
    $env:XSE_SF_GAME_PATH = $gamePath
    Pop-Location
}
