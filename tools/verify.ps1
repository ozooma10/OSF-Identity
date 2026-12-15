[CmdletBinding()]
param([string]$NexusDownloads = '')

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path

$modsPath = $env:XSE_SF_MODS_PATH
$gamePath = $env:XSE_SF_GAME_PATH
$testDownloads = $env:OSF_IDENTITY_TEST_DOWNLOADS
if ($NexusDownloads) { $NexusDownloads = (Resolve-Path -LiteralPath $NexusDownloads).Path }
Push-Location $repoRoot
try {
    # CommonLibSF installs automatically after a build. Keep debug verification private.
    $env:XSE_SF_MODS_PATH = Join-Path $repoRoot 'build\verify-mods'
    $env:XSE_SF_GAME_PATH = $null
    $env:OSF_IDENTITY_TEST_DOWNLOADS = if ($NexusDownloads) { $NexusDownloads } else { $null }
    # -y installs missing xmake packages without prompting, so the same script
    # drives an interactive shell and unattended CI identically.
    & xmake f -m debug -y --test_fixtures=n
    if ($LASTEXITCODE -ne 0) { throw "xmake configure failed with exit code $LASTEXITCODE" }

    foreach ($target in @(
        'OSF Identity',
        'OSFIdentityObserver',
        'npc-appearance-config-tests',
        'npc-appearance-preset-tests'
    )) {
        & xmake build $target
        if ($LASTEXITCODE -ne 0) {
            throw "xmake build failed for '$target' with exit code $LASTEXITCODE"
        }
    }

    $configTests = Join-Path $repoRoot 'build\windows\x64\debug\npc-appearance-config-tests.exe'
    $presetTests = Join-Path $repoRoot 'build\windows\x64\debug\npc-appearance-preset-tests.exe'
    foreach ($test in @($configTests, $presetTests)) {
        if (-not (Test-Path -LiteralPath $test)) { throw "Missing test executable: $test" }
        & $test
        if ($LASTEXITCODE -ne 0) { throw "Test failed with exit code ${LASTEXITCODE}: $test" }
    }

    & python -m unittest tools.tests.npc_appearance_fixture_check_tests tools.tests.runtime_compare_tests tools.tests.runtime_runner_tests
    if ($LASTEXITCODE -ne 0) { throw "Python validation tests failed with exit code $LASTEXITCODE" }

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
    foreach ($dll in 'OSF Identity.dll','OSFIdentityObserver.dll') {
        $verified[$dll] = (Get-FileHash -LiteralPath (Join-Path $repoRoot "build\windows\x64\debug\$dll")).Hash
    }
    $verified | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $repoRoot 'build\verified-debug.json')
    Write-Host '[verify] all OSF Identity checks passed' -ForegroundColor Green
}
finally {
    $env:XSE_SF_MODS_PATH = $modsPath
    $env:XSE_SF_GAME_PATH = $gamePath
    $env:OSF_IDENTITY_TEST_DOWNLOADS = $testDownloads
    Pop-Location
}
