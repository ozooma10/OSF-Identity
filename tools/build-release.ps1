[CmdletBinding()]
param(
    [switch]$SkipVerify,
    [switch]$SkipExamplePack,
    [switch]$SkipPackMaker,
    [switch]$SkipSource,
    [string]$ExamplePackDir = '',
    [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$outRoot = if ($OutDir) { [IO.Path]::GetFullPath($OutDir) } else { Join-Path $repoRoot 'dist' }
$stageBase = Join-Path $repoRoot 'build\release-stage'
$privateModsDir = Join-Path $repoRoot 'build\release-mods'
$privateSymbolsDir = Join-Path $repoRoot 'build\release-symbols'
$exampleSourceRoot = if ($ExamplePackDir) {
    [IO.Path]::GetFullPath($ExamplePackDir)
} else {
    Join-Path $repoRoot 'packaging\example-pack'
}

function Assert-UnderPath([string]$Path, [string]$AllowedRoot, [string]$Label) {
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\', '/')
    $root = [IO.Path]::GetFullPath($AllowedRoot).TrimEnd('\', '/')
    if (-not $full.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to modify path outside ${Label}: $full"
    }
}

function Reset-Directory([string]$Path, [string]$AllowedRoot, [string]$Label) {
    Assert-UnderPath -Path $Path -AllowedRoot $AllowedRoot -Label $Label
    if (Test-Path -LiteralPath $Path) {
        Remove-Item -LiteralPath $Path -Recurse -Force
    }
    [void][IO.Directory]::CreateDirectory($Path)
}

function Write-Utf8File([string]$Path, [string]$Content) {
    $parent = Split-Path -Path $Path -Parent
    if ($parent) {
        [void][IO.Directory]::CreateDirectory($parent)
    }
    $utf8NoBom = [Text.UTF8Encoding]::new($false)
    [IO.File]::WriteAllText($Path, $Content, $utf8NoBom)
}

function Copy-FileAllowlist([string]$Source, [string]$Destination) {
    if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
        throw "Required file not found: $Source"
    }
    $parent = Split-Path -Path $Destination -Parent
    if ($parent) {
        [void][IO.Directory]::CreateDirectory($parent)
    }
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}

function Copy-DirectoryFiles(
    [string]$SourceDir,
    [string]$DestinationDir,
    [string[]]$ExcludeDirNames = @('.git', '.github', '.vs', '.xmake', 'build', 'dist', 'tmp', '__pycache__')
) {
    if (-not (Test-Path -LiteralPath $SourceDir -PathType Container)) {
        throw "Required directory not found: $SourceDir"
    }
    $rootFull = (Resolve-Path -LiteralPath $SourceDir).Path.TrimEnd('\', '/')
    $stack = [Collections.Generic.Stack[string]]::new()
    $stack.Push($rootFull)
    while ($stack.Count -gt 0) {
        $current = $stack.Pop()
        foreach ($dir in [IO.Directory]::GetDirectories($current)) {
            $name = [IO.Path]::GetFileName($dir)
            if ($ExcludeDirNames -contains $name) {
                continue
            }
            $stack.Push($dir)
        }
        foreach ($file in [IO.Directory]::GetFiles($current)) {
            $relative = [IO.Path]::GetRelativePath($rootFull, $file)
            $dest = Join-Path $DestinationDir $relative
            Copy-FileAllowlist -Source $file -Destination $dest
        }
    }
}

function Get-StreamSha256([IO.Stream]$Stream) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $bytes = $sha.ComputeHash($Stream)
        return ([BitConverter]::ToString($bytes) -replace '-', '').ToUpperInvariant()
    }
    finally {
        $sha.Dispose()
    }
}

function New-DeterministicZip([string]$StageRoot, [string]$ZipPath, [string]$AllowedOutRoot) {
    Assert-UnderPath -Path $ZipPath -AllowedRoot $AllowedOutRoot -Label 'output directory'
    $outParent = Split-Path -Path $ZipPath -Parent
    if ($outParent) {
        [void][IO.Directory]::CreateDirectory($outParent)
    }
    if (Test-Path -LiteralPath $ZipPath) {
        Remove-Item -LiteralPath $ZipPath -Force
    }

    $stageFull = (Resolve-Path -LiteralPath $StageRoot).Path
    $files = @(Get-ChildItem -LiteralPath $stageFull -Recurse -File | ForEach-Object {
        $rel = [IO.Path]::GetRelativePath($stageFull, $_.FullName).Replace('\', '/')
        [PSCustomObject]@{
            FullName = $_.FullName
            EntryName = $rel
            Length = $_.Length
            Sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToUpperInvariant()
        }
    } | Sort-Object { $_.EntryName.ToLowerInvariant() }, EntryName)

    if ($files.Count -eq 0) {
        throw "Refusing to create empty archive: $ZipPath"
    }

    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($f in $files) {
        if ($f.Length -le 0) {
            throw "Refusing to package empty file '$($f.EntryName)' into $ZipPath"
        }
        if (-not $seen.Add($f.EntryName)) {
            throw "Duplicate case-insensitive archive entry '$($f.EntryName)' in $ZipPath"
        }
    }

    $archive = [IO.Compression.ZipFile]::Open($ZipPath, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($f in $files) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive,
                $f.FullName,
                $f.EntryName,
                [IO.Compression.CompressionLevel]::Optimal
            )
        }
    }
    finally {
        $archive.Dispose()
    }

    # Reopen archive and verify every entry count, name, length, and SHA-256.
    $verify = [IO.Compression.ZipFile]::OpenRead($ZipPath)
    try {
        $actualEntries = @($verify.Entries | Where-Object { $_.Name -ne '' })
        if ($actualEntries.Count -ne $files.Count) {
            throw "Archive entry count mismatch in ${ZipPath}: expected $($files.Count), got $($actualEntries.Count)"
        }
        $expectedByName = @{}
        foreach ($f in $files) {
            $expectedByName[$f.EntryName] = $f
        }
        foreach ($entry in $actualEntries) {
            if ($entry.FullName.Contains('\')) {
                throw "Archive entry contains backslash in ${ZipPath}: $($entry.FullName)"
            }
            if (-not $expectedByName.ContainsKey($entry.FullName)) {
                throw "Unexpected archive entry in ${ZipPath}: $($entry.FullName)"
            }
            $expected = $expectedByName[$entry.FullName]
            if ($entry.Length -ne $expected.Length) {
                throw "Entry length mismatch for '$($entry.FullName)' in $ZipPath"
            }
            $stream = $entry.Open()
            try {
                $actualHash = Get-StreamSha256 -Stream $stream
            }
            finally {
                $stream.Dispose()
            }
            if ($actualHash -cne $expected.Sha256) {
                throw "Entry SHA-256 mismatch for '$($entry.FullName)' in $ZipPath"
            }
        }
    }
    finally {
        $verify.Dispose()
    }

    return $files
}

function Get-SingleMatch([string]$FilePath, [string]$Pattern, [string]$Label) {
    if (-not (Test-Path -LiteralPath $FilePath -PathType Leaf)) {
        throw "Required file missing for ${Label}: $FilePath"
    }
    $text = Get-Content -LiteralPath $FilePath -Raw
    $match = [Regex]::Match($text, $Pattern)
    if (-not $match.Success) {
        throw "Could not parse $Label from $FilePath"
    }
    return $match.Groups[1].Value
}

function Get-XmakeGlobalDir {
    if ($env:XMAKE_GLOBALDIR) {
        return $env:XMAKE_GLOBALDIR
    }
    if ($env:LOCALAPPDATA) {
        return Join-Path $env:LOCALAPPDATA '.xmake'
    }
    return Join-Path $HOME '.xmake'
}

function Find-XmakePackageIncludeDir([string]$PackageName, [string]$Version, [string]$HeaderProbe) {
    $xmakeOutput = @(& xmake show -P $repoRoot -l packages 2>$null)
    $inPackage = $false
    foreach ($line in $xmakeOutput) {
        $clean = [Regex]::Replace($line, '\x1b\[[0-9;]*m', '')
        if ($clean -match "require\($([Regex]::Escape($PackageName))\b") {
            $inPackage = $true
            continue
        }
        if ($inPackage -and $clean -match 'require\(') {
            $inPackage = $false
        }
        if ($inPackage -and $clean -match 'sysincludedirs:\s*(.+)$') {
            $candidate = $Matches[1].Trim()
            if ($candidate -and (Test-Path -LiteralPath (Join-Path $candidate $HeaderProbe) -PathType Leaf)) {
                return $candidate
            }
        }
    }

    $globalDir = Get-XmakeGlobalDir
    $letter = $PackageName.Substring(0, 1).ToLowerInvariant()
    $pkgRoot = Join-Path $globalDir "packages\$letter\$PackageName\v$Version"
    if (Test-Path -LiteralPath $pkgRoot -PathType Container) {
        foreach ($hashDir in (Get-ChildItem -LiteralPath $pkgRoot -Directory | Sort-Object Name)) {
            $inc = Join-Path $hashDir.FullName 'include'
            if (Test-Path -LiteralPath (Join-Path $inc $HeaderProbe) -PathType Leaf) {
                return $inc
            }
        }
    }
    return $null
}

function Stage-SpdlogSources([string]$Version, [string]$DestDir, [string]$LicensePath) {
    Copy-FileAllowlist -Source $LicensePath -Destination (Join-Path $DestDir 'LICENSE')

    # 1. Rebuilding inside an extracted release source snapshot: copy local ThirdParty directly.
    $localThirdParty = Join-Path $repoRoot "ThirdParty\spdlog-$Version"
    if ((Test-Path -LiteralPath (Join-Path $localThirdParty 'include\spdlog\spdlog.h') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $localThirdParty 'src\spdlog.cpp') -PathType Leaf)) {
        Copy-DirectoryFiles -SourceDir (Join-Path $localThirdParty 'include') -DestinationDir (Join-Path $DestDir 'include')
        Copy-DirectoryFiles -SourceDir (Join-Path $localThirdParty 'src') -DestinationDir (Join-Path $DestDir 'src')
        if (Test-Path -LiteralPath (Join-Path $localThirdParty 'cmake') -PathType Container) {
            Copy-DirectoryFiles -SourceDir (Join-Path $localThirdParty 'cmake') -DestinationDir (Join-Path $DestDir 'cmake')
        }
        if (Test-Path -LiteralPath (Join-Path $localThirdParty 'CMakeLists.txt') -PathType Leaf) {
            Copy-FileAllowlist -Source (Join-Path $localThirdParty 'CMakeLists.txt') -Destination (Join-Path $DestDir 'CMakeLists.txt')
        }
        return $true
    }

    $globalDir = Get-XmakeGlobalDir
    $cachePackagesRoot = Join-Path $globalDir 'cache\packages'
    if (Test-Path -LiteralPath $cachePackagesRoot -PathType Container) {
        # 2. Extract allowlisted build/source trees from xmake's cached upstream spdlog zip.
        $cachedZip = Get-ChildItem -LiteralPath $cachePackagesRoot -Recurse -File -Filter "spdlog-v$Version.zip" -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTimeUtc -Descending |
            Select-Object -First 1
        if ($cachedZip) {
            $prefix = "spdlog-$Version/"
            $allowedSubpaths = @('cmake/', 'include/', 'src/')
            $zip = [IO.Compression.ZipFile]::OpenRead($cachedZip.FullName)
            try {
                foreach ($entry in $zip.Entries) {
                    if ($entry.Name -eq '') { continue }
                    $norm = $entry.FullName.Replace('\', '/')
                    if (-not $norm.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) { continue }
                    $rel = $norm.Substring($prefix.Length)
                    $includeEntry = ($rel -ceq 'CMakeLists.txt')
                    if (-not $includeEntry) {
                        foreach ($sub in $allowedSubpaths) {
                            if ($rel.StartsWith($sub, [StringComparison]::OrdinalIgnoreCase)) {
                                $includeEntry = $true
                                break
                            }
                        }
                    }
                    if (-not $includeEntry) { continue }
                    $dest = Join-Path $DestDir ($rel -replace '/', '\')
                    $parent = Split-Path -Path $dest -Parent
                    if ($parent) { [void][IO.Directory]::CreateDirectory($parent) }
                    [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest, $true)
                }
            }
            finally {
                $zip.Dispose()
            }
            if ((Test-Path -LiteralPath (Join-Path $DestDir 'include\spdlog\spdlog.h') -PathType Leaf) -and
                (Test-Path -LiteralPath (Join-Path $DestDir 'src\spdlog.cpp') -PathType Leaf)) {
                return $true
            }
        }

        # 3. Copy from extracted source cache if present.
        $cachedSourceDir = Get-ChildItem -LiteralPath $cachePackagesRoot -Recurse -Directory -Filter 'source' -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -like "*\s\spdlog\v$Version\source" } |
            Sort-Object LastWriteTimeUtc -Descending |
            Select-Object -First 1
        if ($cachedSourceDir -and
            (Test-Path -LiteralPath (Join-Path $cachedSourceDir.FullName 'include\spdlog\spdlog.h') -PathType Leaf) -and
            (Test-Path -LiteralPath (Join-Path $cachedSourceDir.FullName 'src\spdlog.cpp') -PathType Leaf)) {
            Copy-DirectoryFiles -SourceDir (Join-Path $cachedSourceDir.FullName 'include') -DestinationDir (Join-Path $DestDir 'include')
            Copy-DirectoryFiles -SourceDir (Join-Path $cachedSourceDir.FullName 'src') -DestinationDir (Join-Path $DestDir 'src')
            if (Test-Path -LiteralPath (Join-Path $cachedSourceDir.FullName 'cmake') -PathType Container) {
                Copy-DirectoryFiles -SourceDir (Join-Path $cachedSourceDir.FullName 'cmake') -DestinationDir (Join-Path $DestDir 'cmake')
            }
            if (Test-Path -LiteralPath (Join-Path $cachedSourceDir.FullName 'CMakeLists.txt') -PathType Leaf) {
                Copy-FileAllowlist -Source (Join-Path $cachedSourceDir.FullName 'CMakeLists.txt') -Destination (Join-Path $DestDir 'CMakeLists.txt')
            }
            return $true
        }
    }

    # 4. Fallback when only the compiled xmake package is cached: stage installed headers + license.
    $spdInclude = Find-XmakePackageIncludeDir -PackageName 'spdlog' -Version $Version -HeaderProbe 'spdlog\spdlog.h'
    if ($spdInclude) {
        Copy-DirectoryFiles -SourceDir $spdInclude -DestinationDir (Join-Path $DestDir 'include')
        Write-Warning "Full spdlog v$Version upstream source archive was not found in xmake cache; packaged installed headers and license only."
        return $false
    }

    throw "Could not locate spdlog v$Version headers or sources in ThirdParty or xmake cache."
}

function Validate-ExamplePackRoot([string]$PacksRoot) {
    if (-not (Test-Path -LiteralPath $PacksRoot -PathType Container)) {
        throw "Example pack directory not found: $PacksRoot"
    }

    $strayRootFiles = @(Get-ChildItem -LiteralPath $PacksRoot -File)
    if ($strayRootFiles.Count -gt 0) {
        throw "Files directly under example pack root are not allowed by PackDiscovery: $($strayRootFiles[0].FullName)"
    }

    $packDirs = @(Get-ChildItem -LiteralPath $PacksRoot -Directory | Sort-Object Name)
    if ($packDirs.Count -eq 0) {
        throw "Example pack root contains no pack folders: $PacksRoot"
    }

    $disallowedExtensions = @('.dll', '.pdb', '.exe', '.lib', '.obj', '.ba2', '.esm', '.esp', '.esl')
    $totalPresets = 0

    foreach ($packDir in $packDirs) {
        if ($packDir.Name.StartsWith('.')) {
            throw "Hidden directory not allowed in example pack: $($packDir.FullName)"
        }

        foreach ($rootFile in (Get-ChildItem -LiteralPath $packDir.FullName -File)) {
            $ext = $rootFile.Extension.ToLowerInvariant()
            if ($disallowedExtensions -contains $ext) {
                throw "Disallowed binary/plugin file in example pack: $($rootFile.FullName)"
            }
            if ($ext -eq '.npc') {
                throw "Preset file placed at pack root (must be under <OwningPlugin>/): $($rootFile.FullName)"
            }
            if ($ext -eq '.json' -and $rootFile.BaseName -match '^[0-9A-Fa-f]{1,8}$') {
                $val = [Convert]::ToUInt32($rootFile.BaseName, 16)
                if ($val -le 0x00FFFFFF) {
                    throw "Preset JSON placed at pack root (must be under <OwningPlugin>/): $($rootFile.FullName)"
                }
            }
        }

        $pluginDirs = @(Get-ChildItem -LiteralPath $packDir.FullName -Directory | Sort-Object Name)
        if ($pluginDirs.Count -eq 0) {
            throw "Example pack '$($packDir.Name)' contains no owning-plugin directory."
        }

        $packTargets = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
        foreach ($pluginDir in $pluginDirs) {
            if ($pluginDir.Name -notmatch '^[^\\/:|]+\.(esm|esp|esl)$') {
                throw "Invalid owning-plugin folder name in example pack: $($pluginDir.FullName)"
            }
            $nestedDirs = @(Get-ChildItem -LiteralPath $pluginDir.FullName -Directory)
            if ($nestedDirs.Count -gt 0) {
                throw "Nested directories are not supported inside plugin folder: $($nestedDirs[0].FullName)"
            }

            $pluginFiles = @(Get-ChildItem -LiteralPath $pluginDir.FullName -File | Sort-Object Name)
            $seenNames = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
            foreach ($file in $pluginFiles) {
                if (-not $seenNames.Add($file.Name)) {
                    throw "Case-insensitive duplicate filename in example pack: $($file.FullName)"
                }
                $ext = $file.Extension.ToLowerInvariant()
                if ($disallowedExtensions -contains $ext) {
                    throw "Disallowed binary/plugin file in example pack: $($file.FullName)"
                }
                if ($ext -notin @('.npc', '.json')) {
                    continue
                }
                if ($file.Length -le 0 -or $file.Length -gt 33554432) {
                    throw "Preset file size outside accepted range (1..32 MiB) in example pack: $($file.FullName)"
                }
                if ($file.BaseName -notmatch '^[0-9A-Fa-f]{1,8}$') {
                    throw "Invalid local FormID filename in example pack: $($file.FullName)"
                }
                $localId = [Convert]::ToUInt32($file.BaseName, 16)
                if ($localId -gt 0x00FFFFFF) {
                    throw "Local FormID exceeds 00FFFFFF in example pack: $($file.FullName)"
                }
                $targetKey = "$($pluginDir.Name.ToLowerInvariant()):$localId"
                if (-not $packTargets.Add($targetKey)) {
                    throw "Duplicate target in example pack '$($packDir.Name)': $($pluginDir.Name):$($localId.ToString('X8'))"
                }
                $totalPresets++
            }
        }
    }

    if ($totalPresets -le 0) {
        throw "Example pack root contains no valid .npc or .json presets: $PacksRoot"
    }
}

function Get-GitHeadSha([string]$Directory, [string]$FallbackName) {
    if (Test-Path -LiteralPath (Join-Path $Directory '.git')) {
        $sha = (& git -C $Directory rev-parse HEAD 2>$null | Select-Object -First 1)
        if ($LASTEXITCODE -eq 0 -and $sha -match '^[0-9a-fA-F]{40}$') {
            return $sha.Trim()
        }
    }
    $existingBuildTxt = Join-Path $repoRoot 'BUILD.txt'
    if (Test-Path -LiteralPath $existingBuildTxt -PathType Leaf) {
        $text = Get-Content -LiteralPath $existingBuildTxt -Raw
        $m = [Regex]::Match($text, "(?m)^$([Regex]::Escape($FallbackName))\s+([0-9a-fA-F]{40})\s*$")
        if ($m.Success) {
            return $m.Groups[1].Value
        }
    }
    return 'snapshot'
}

$savedModsPath = $env:XSE_SF_MODS_PATH
$savedGamePath = $env:XSE_SF_GAME_PATH

Push-Location $repoRoot
try {
    $xmakePath = Join-Path $repoRoot 'xmake.lua'
    $sharedXmakePath = Join-Path $repoRoot 'lib\commonlibsf\lib\commonlib-shared\xmake.lua'

    $version = Get-SingleMatch -FilePath $xmakePath -Pattern 'set_version\("([^"]+)"\)' -Label 'project version'
    $glazeVersion = Get-SingleMatch -FilePath $xmakePath -Pattern 'add_requires\("glaze\s+v?([0-9][^"\s]*)"' -Label 'glaze version'
    $spdlogVersion = Get-SingleMatch -FilePath $sharedXmakePath -Pattern 'add_requires\("spdlog\s+v?([0-9][^"\s]*)"' -Label 'spdlog version'

    $glazeLicensePath = Join-Path $repoRoot "packaging\licenses\glaze-$glazeVersion-LICENSE.txt"
    $spdlogLicensePath = Join-Path $repoRoot "packaging\licenses\spdlog-$spdlogVersion-LICENSE.txt"
    $noticeInputs = @(
        @{ Header = 'lib/commonlibsf/COPYING'; Path = Join-Path $repoRoot 'lib\commonlibsf\COPYING' }
        @{ Header = 'lib/commonlibsf/EXCEPTIONS'; Path = Join-Path $repoRoot 'lib\commonlibsf\EXCEPTIONS' }
        @{ Header = 'lib/commonlibsf/res/license/commonlibsse'; Path = Join-Path $repoRoot 'lib\commonlibsf\res\license\commonlibsse' }
        @{ Header = 'lib/commonlibsf/lib/commonlib-shared/LICENSE'; Path = Join-Path $repoRoot 'lib\commonlibsf\lib\commonlib-shared\LICENSE' }
        @{ Header = 'lib/commonlibsf/lib/commonlib-shared/EXCEPTIONS'; Path = Join-Path $repoRoot 'lib\commonlibsf\lib\commonlib-shared\EXCEPTIONS' }
        @{ Header = "ThirdParty/glaze-$glazeVersion/LICENSE"; Path = $glazeLicensePath }
        @{ Header = "ThirdParty/spdlog-$spdlogVersion/LICENSE"; Path = $spdlogLicensePath }
    )
    foreach ($notice in $noticeInputs) {
        if (-not (Test-Path -LiteralPath $notice.Path -PathType Leaf)) {
            throw "Required third-party notice file missing: $($notice.Path)"
        }
    }

    if (-not $SkipVerify) {
        $verifyScript = Join-Path $PSScriptRoot 'verify.ps1'
        if (-not (Test-Path -LiteralPath $verifyScript -PathType Leaf)) {
            throw "Verification script not found (pass -SkipVerify when building from a release source snapshot): $verifyScript"
        }
        & $verifyScript
    }

    # Isolate production build outputs from live MO2/game directories.
    Reset-Directory -Path $privateModsDir -AllowedRoot (Join-Path $repoRoot 'build') -Label 'build directory'
    $env:XSE_SF_MODS_PATH = $privateModsDir
    $env:XSE_SF_GAME_PATH = $null

    & xmake f -P $repoRoot -m releasedbg -y --test_fixtures=n --recovery_tests=n
    if ($LASTEXITCODE -ne 0) { throw "xmake release configure failed with exit code $LASTEXITCODE" }
    & xmake build -P $repoRoot 'OSF Identity'
    if ($LASTEXITCODE -ne 0) { throw "release build failed with exit code $LASTEXITCODE" }

    $dll = Join-Path $repoRoot 'build\windows\x64\releasedbg\OSF Identity.dll'
    $pdb = Join-Path $repoRoot 'build\windows\x64\releasedbg\OSF Identity.pdb'
    if (-not (Test-Path -LiteralPath $dll -PathType Leaf)) { throw "Release DLL not found: $dll" }
    $builtDllHash = (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash.ToUpperInvariant()

    # Check private CommonLibSF install output if present.
    $installedDll = Join-Path $privateModsDir 'OSF Identity\SFSE\Plugins\OSF Identity.dll'
    if (Test-Path -LiteralPath $installedDll -PathType Leaf) {
        $installedDllHash = (Get-FileHash -LiteralPath $installedDll -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($installedDllHash -cne $builtDllHash) {
            throw "Private install DLL hash mismatch: built=$builtDllHash installed=$installedDllHash"
        }
    }
    $unexpectedPrivatePreset = Get-ChildItem -LiteralPath $privateModsDir -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Extension -in @('.npc', '.json') } |
        Select-Object -First 1
    if ($unexpectedPrivatePreset) {
        throw "Production build unexpectedly installed a preset fixture: $($unexpectedPrivatePreset.FullName)"
    }

    # Retain matching PDB privately outside release archives.
    $privatePdbCopy = $null
    if (Test-Path -LiteralPath $pdb -PathType Leaf) {
        [void][IO.Directory]::CreateDirectory($privateSymbolsDir)
        $privatePdbCopy = Join-Path $privateSymbolsDir "OSF Identity-$version.pdb"
        Copy-Item -LiteralPath $pdb -Destination $privatePdbCopy -Force
    }

    [void][IO.Directory]::CreateDirectory($outRoot)
    Reset-Directory -Path $stageBase -AllowedRoot (Join-Path $repoRoot 'build') -Label 'build directory'

    # Assemble Third Party Notices.txt cleanly from verified license inputs.
    $noticeParts = [Collections.Generic.List[string]]::new()
    foreach ($notice in $noticeInputs) {
        $rawText = (Get-Content -LiteralPath $notice.Path -Raw).TrimEnd("`r", "`n")
        $noticeParts.Add("$($notice.Header)`n$rawText")
    }
    $thirdPartyNoticesText = ($noticeParts -join "`n`n`n") + "`n"

    $releaseArchives = [Collections.Generic.List[object]]::new()

    # -------------------------------------------------------------------------
    # 1. Main Framework Archive (DLL + Docs/OSF Identity notices & guides)
    # -------------------------------------------------------------------------
    $mainStage = Join-Path $stageBase 'main'
    Reset-Directory -Path $mainStage -AllowedRoot $stageBase -Label 'staging directory'

    Copy-FileAllowlist -Source $dll -Destination (Join-Path $mainStage 'SFSE\Plugins\OSF Identity.dll')
    Copy-FileAllowlist -Source (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $mainStage 'Docs\OSF Identity\LICENSE.txt')
    Copy-FileAllowlist -Source (Join-Path $repoRoot 'docs\AUTHOR_GUIDE.md') -Destination (Join-Path $mainStage 'Docs\OSF Identity\AUTHOR_GUIDE.md')
    Copy-FileAllowlist -Source (Join-Path $repoRoot 'docs\TROUBLESHOOTING.md') -Destination (Join-Path $mainStage 'Docs\OSF Identity\TROUBLESHOOTING.md')
    Write-Utf8File -Path (Join-Path $mainStage 'Docs\OSF Identity\Third Party Notices.txt') -Content $thirdPartyNoticesText

    $mainReadme = @"
OSF Identity $version  |  Runtime NPC Appearance Framework

For Starfield Steam 1.16.244.0 with matching SFSE and Address Library for
SFSE Plugins. Install this main ZIP with MO2 or Vortex and launch via SFSE.

To see changes in game, install an appearance pack separately (or install the
optional OSF-Identity-$version-Example-Pack.zip to verify your setup). The
main framework contains no presets.

Pack authors and players making their own packs can use the optional
OSF-Identity-$version-Pack-Maker.zip (or follow AUTHOR_GUIDE.md).
One example path for Sarah Morgan is:

  Data/SFSE/Plugins/OSFIdentity/Packs/MyPack/Starfield.esm/00005983.npc

Creation Kit / CharGenMenu .npc exports and CharGenMenu Version 2 .json
exports are supported. The NPC's name, dialogue, and quest role stay the same.
If multiple valid packs target the same NPC, the alphabetically earliest pack
folder wins. Fully quit Starfield before adding, removing, or editing packs.

See TROUBLESHOOTING.md and check the log under Documents at:
  My Games/Starfield/SFSE/Logs/OSF Identity.log

By ozooma10. Licensed under GPL version 3 (see LICENSE.txt and
Third Party Notices.txt). The matching source archive is provided separately
as OSF-Identity-$version-Source.zip.
"@
    Write-Utf8File -Path (Join-Path $mainStage 'Docs\OSF Identity\README.txt') -Content ($mainReadme.TrimEnd("`r", "`n") + "`n")

    if (Test-Path -LiteralPath (Join-Path $mainStage 'SFSE\Plugins\OSFIdentity\Packs')) {
        throw 'Main staging unexpectedly contains a runtime Packs directory.'
    }
    $mainPresetLeak = Get-ChildItem -LiteralPath $mainStage -Recurse -File |
        Where-Object { $_.Extension -in @('.npc', '.json', '.pdb') } |
        Select-Object -First 1
    if ($mainPresetLeak) {
        throw "Main staging unexpectedly contains disallowed file: $($mainPresetLeak.FullName)"
    }

    $mainZipPath = Join-Path $outRoot "OSF-Identity-$version.zip"
    $mainEntries = New-DeterministicZip -StageRoot $mainStage -ZipPath $mainZipPath -AllowedOutRoot $outRoot

    # Strict Payload.ps1-compatible allowlist verification on the Main archive.
    $expectedMainEntries = @(
        'Docs/OSF Identity/AUTHOR_GUIDE.md',
        'Docs/OSF Identity/LICENSE.txt',
        'Docs/OSF Identity/README.txt',
        'Docs/OSF Identity/Third Party Notices.txt',
        'Docs/OSF Identity/TROUBLESHOOTING.md',
        'SFSE/Plugins/OSF Identity.dll'
    ) | Sort-Object { $_.ToLowerInvariant() }, { $_ }
    $actualMainNames = @($mainEntries | ForEach-Object { $_.EntryName })
    if (($actualMainNames -join "`n") -cne ($expectedMainEntries -join "`n")) {
        throw "Main archive entry allowlist mismatch.`nExpected:`n$($expectedMainEntries -join "`n")`nActual:`n$($actualMainNames -join "`n")"
    }
    $nonDocMain = @($mainEntries | Where-Object { $_.EntryName -notlike 'Docs/*' })
    if ($nonDocMain.Count -ne 1 -or $nonDocMain[0].EntryName -cne 'SFSE/Plugins/OSF Identity.dll' -or $nonDocMain[0].Sha256 -cne $builtDllHash) {
        throw 'Main archive DLL verification failed.'
    }

    $releaseArchives.Add([PSCustomObject]@{
        Kind = 'main'
        Path = $mainZipPath
        Size = (Get-Item -LiteralPath $mainZipPath).Length
        Sha256 = (Get-FileHash -LiteralPath $mainZipPath -Algorithm SHA256).Hash.ToUpperInvariant()
    })

    # -------------------------------------------------------------------------
    # 2. Optional Example Pack Archive
    # -------------------------------------------------------------------------
    $exampleZipPath = Join-Path $outRoot "OSF-Identity-$version-Example-Pack.zip"
    if (-not $SkipExamplePack) {
        Validate-ExamplePackRoot -PacksRoot $exampleSourceRoot

        $exampleStage = Join-Path $stageBase 'example-pack'
        Reset-Directory -Path $exampleStage -AllowedRoot $stageBase -Label 'staging directory'
        $stagedPacksRoot = Join-Path $exampleStage 'SFSE\Plugins\OSFIdentity\Packs'
        Copy-DirectoryFiles -SourceDir $exampleSourceRoot -DestinationDir $stagedPacksRoot

        $exampleEntries = New-DeterministicZip -StageRoot $exampleStage -ZipPath $exampleZipPath -AllowedOutRoot $outRoot
        foreach ($entry in $exampleEntries) {
            if (-not $entry.EntryName.StartsWith('SFSE/Plugins/OSFIdentity/Packs/', [StringComparison]::Ordinal)) {
                throw "Unexpected path in example pack archive: $($entry.EntryName)"
            }
            if ($entry.EntryName -match '\.(dll|pdb|exe)$') {
                throw "Disallowed binary in example pack archive: $($entry.EntryName)"
            }
        }
        $examplePresets = @($exampleEntries | Where-Object { $_.EntryName -match '\.(npc|json)$' })
        if ($examplePresets.Count -le 0) {
            throw 'Example pack archive contains no preset files.'
        }

        $releaseArchives.Add([PSCustomObject]@{
            Kind = 'example-pack'
            Path = $exampleZipPath
            Size = (Get-Item -LiteralPath $exampleZipPath).Length
            Sha256 = (Get-FileHash -LiteralPath $exampleZipPath -Algorithm SHA256).Hash.ToUpperInvariant()
        })
    }

    # -------------------------------------------------------------------------
    # 3. Optional Pack Maker Archive (Offline HTML + Thin Windows Helper/CLI)
    # -------------------------------------------------------------------------
    $packMakerZipPath = Join-Path $outRoot "OSF-Identity-$version-Pack-Maker.zip"
    if (-not $SkipPackMaker) {
        $packMakerSourceRoot = Join-Path $repoRoot 'tools\pack-maker'
        $packMakerStage = Join-Path $stageBase 'pack-maker'
        Reset-Directory -Path $packMakerStage -AllowedRoot $stageBase -Label 'staging directory'

        $stagedHtmlPath = Join-Path $packMakerStage 'OSF-Identity-Pack-Maker.html'
        $checkedInHtmlPath = Join-Path $packMakerSourceRoot 'OSF-Identity-Pack-Maker.html'
        $buildHtmlScript = Join-Path $packMakerSourceRoot 'build.py'
        $emblemSvgPath = Join-Path $repoRoot 'packaging\branding\osf-identity-emblem.svg'
        $pythonExe = $null
        $pythonCmd = Get-Command python -ErrorAction SilentlyContinue
        if ($pythonCmd -and $pythonCmd.Source -and ($pythonCmd.Source -notlike '*\WindowsApps\python*.exe')) {
            & $pythonCmd.Source -c 'import sys' 2>$null
            if ($LASTEXITCODE -eq 0) {
                $pythonExe = $pythonCmd.Source
            }
        }
        if ($pythonExe -and (Test-Path -LiteralPath $buildHtmlScript -PathType Leaf) -and (Test-Path -LiteralPath $emblemSvgPath -PathType Leaf)) {
            & $pythonExe $buildHtmlScript --out $stagedHtmlPath
            if ($LASTEXITCODE -ne 0) { throw "Pack Maker HTML bundle build failed with exit code $LASTEXITCODE" }
            if (Test-Path -LiteralPath $checkedInHtmlPath -PathType Leaf) {
                $stagedHash = (Get-FileHash -LiteralPath $stagedHtmlPath -Algorithm SHA256).Hash
                $checkedInHash = (Get-FileHash -LiteralPath $checkedInHtmlPath -Algorithm SHA256).Hash
                if ($stagedHash -cne $checkedInHash) {
                    throw "Checked-in OSF-Identity-Pack-Maker.html is out of date with tools/pack-maker/src or catalog.json; run 'python tools/pack-maker/build.py' before building a release."
                }
            }
        } else {
            Copy-FileAllowlist -Source $checkedInHtmlPath -Destination $stagedHtmlPath
        }

        Copy-FileAllowlist -Source (Join-Path $packMakerSourceRoot 'OSF-Identity-Pack-Maker.cmd') -Destination (Join-Path $packMakerStage 'OSF-Identity-Pack-Maker.cmd')
        Copy-FileAllowlist -Source (Join-Path $packMakerSourceRoot 'osf-pack-maker.ps1') -Destination (Join-Path $packMakerStage 'osf-pack-maker.ps1')
        Copy-FileAllowlist -Source (Join-Path $packMakerSourceRoot 'mo2-plugin\osf_identity_pack_maker.py') -Destination (Join-Path $packMakerStage 'mo2-plugin\osf_identity_pack_maker.py')
        Copy-FileAllowlist -Source (Join-Path $packMakerSourceRoot 'catalog.json') -Destination (Join-Path $packMakerStage 'catalog.json')
        Copy-FileAllowlist -Source (Join-Path $packMakerSourceRoot 'README.txt') -Destination (Join-Path $packMakerStage 'README.txt')
        Copy-FileAllowlist -Source (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $packMakerStage 'LICENSE.txt')

        $packMakerEntries = New-DeterministicZip -StageRoot $packMakerStage -ZipPath $packMakerZipPath -AllowedOutRoot $outRoot
        $expectedPackMakerEntries = @(
            'catalog.json',
            'LICENSE.txt',
            'mo2-plugin/osf_identity_pack_maker.py',
            'OSF-Identity-Pack-Maker.cmd',
            'OSF-Identity-Pack-Maker.html',
            'osf-pack-maker.ps1',
            'README.txt'
        ) | Sort-Object { $_.ToLowerInvariant() }, { $_ }
        $actualPackMakerNames = @($packMakerEntries | ForEach-Object { $_.EntryName })
        if (($actualPackMakerNames -join "`n") -cne ($expectedPackMakerEntries -join "`n")) {
            throw "Pack Maker archive entry allowlist mismatch.`nExpected:`n$($expectedPackMakerEntries -join "`n")`nActual:`n$($actualPackMakerNames -join "`n")"
        }

        $releaseArchives.Add([PSCustomObject]@{
            Kind = 'pack-maker'
            Path = $packMakerZipPath
            Size = (Get-Item -LiteralPath $packMakerZipPath).Length
            Sha256 = (Get-FileHash -LiteralPath $packMakerZipPath -Algorithm SHA256).Hash.ToUpperInvariant()
        })
    }

    # -------------------------------------------------------------------------
    # 4. Release Source Archive (GPL-3.0 Corresponding Source + ThirdParty)
    # -------------------------------------------------------------------------
    $sourceZipPath = Join-Path $outRoot "OSF-Identity-$version-Source.zip"
    if (-not $SkipSource) {
        $sourceStage = Join-Path $stageBase 'source'
        Reset-Directory -Path $sourceStage -AllowedRoot $stageBase -Label 'staging directory'

        # Core project build, source, docs, notices, and example pack.
        Copy-FileAllowlist -Source (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $sourceStage 'LICENSE')
        Copy-FileAllowlist -Source $xmakePath -Destination (Join-Path $sourceStage 'xmake.lua')
        Copy-FileAllowlist -Source (Join-Path $repoRoot 'docs\AUTHOR_GUIDE.md') -Destination (Join-Path $sourceStage 'docs\AUTHOR_GUIDE.md')
        Copy-FileAllowlist -Source (Join-Path $repoRoot 'docs\TROUBLESHOOTING.md') -Destination (Join-Path $sourceStage 'docs\TROUBLESHOOTING.md')
        Copy-FileAllowlist -Source (Join-Path $repoRoot 'tools\build-release.ps1') -Destination (Join-Path $sourceStage 'tools\build-release.ps1')
        Copy-DirectoryFiles -SourceDir (Join-Path $repoRoot 'src') -DestinationDir (Join-Path $sourceStage 'src')
        Copy-DirectoryFiles -SourceDir (Join-Path $repoRoot 'packaging\licenses') -DestinationDir (Join-Path $sourceStage 'packaging\licenses')
        if (Test-Path -LiteralPath (Join-Path $repoRoot 'packaging\example-pack') -PathType Container) {
            Copy-DirectoryFiles -SourceDir (Join-Path $repoRoot 'packaging\example-pack') -DestinationDir (Join-Path $sourceStage 'packaging\example-pack')
        }
        if (Test-Path -LiteralPath (Join-Path $repoRoot 'tools\pack-maker') -PathType Container) {
            Copy-DirectoryFiles -SourceDir (Join-Path $repoRoot 'tools\pack-maker') -DestinationDir (Join-Path $sourceStage 'tools\pack-maker')
        }
        if (Test-Path -LiteralPath (Join-Path $repoRoot 'packaging\branding\osf-identity-emblem.svg') -PathType Leaf) {
            Copy-FileAllowlist -Source (Join-Path $repoRoot 'packaging\branding\osf-identity-emblem.svg') -Destination (Join-Path $sourceStage 'packaging\branding\osf-identity-emblem.svg')
        }

        # Allowlisted CommonLibSF and commonlib-shared sources + licenses.
        $clsfRoot = Join-Path $repoRoot 'lib\commonlibsf'
        $clsfDest = Join-Path $sourceStage 'lib\commonlibsf'
        foreach ($relFile in @('COPYING', 'EXCEPTIONS', 'xmake.lua')) {
            Copy-FileAllowlist -Source (Join-Path $clsfRoot $relFile) -Destination (Join-Path $clsfDest $relFile)
        }
        foreach ($relDir in @('include', 'res', 'src')) {
            Copy-DirectoryFiles -SourceDir (Join-Path $clsfRoot $relDir) -DestinationDir (Join-Path $clsfDest $relDir)
        }

        $sharedRoot = Join-Path $clsfRoot 'lib\commonlib-shared'
        $sharedDest = Join-Path $clsfDest 'lib\commonlib-shared'
        foreach ($relFile in @('EXCEPTIONS', 'LICENSE', 'xmake.lua')) {
            Copy-FileAllowlist -Source (Join-Path $sharedRoot $relFile) -Destination (Join-Path $sharedDest $relFile)
        }
        foreach ($relDir in @('include', 'res', 'src')) {
            Copy-DirectoryFiles -SourceDir (Join-Path $sharedRoot $relDir) -DestinationDir (Join-Path $sharedDest $relDir)
        }

        # ThirdParty reference headers/sources + licenses.
        $glazeDest = Join-Path $sourceStage "ThirdParty\glaze-$glazeVersion"
        Copy-FileAllowlist -Source $glazeLicensePath -Destination (Join-Path $glazeDest 'LICENSE')
        $localGlazeInclude = Join-Path $repoRoot "ThirdParty\glaze-$glazeVersion\include"
        $glazeInclude = if (Test-Path -LiteralPath (Join-Path $localGlazeInclude 'glaze\glaze.hpp') -PathType Leaf) {
            $localGlazeInclude
        } else {
            Find-XmakePackageIncludeDir -PackageName 'glaze' -Version $glazeVersion -HeaderProbe 'glaze\glaze.hpp'
        }
        if (-not $glazeInclude) {
            throw "Could not locate Glaze v$glazeVersion headers in ThirdParty or xmake packages."
        }
        Copy-DirectoryFiles -SourceDir $glazeInclude -DestinationDir (Join-Path $glazeDest 'include')

        $spdlogDest = Join-Path $sourceStage "ThirdParty\spdlog-$spdlogVersion"
        $spdlogHasFullSource = Stage-SpdlogSources -Version $spdlogVersion -DestDir $spdlogDest -LicensePath $spdlogLicensePath

        $clsfSha = Get-GitHeadSha -Directory $clsfRoot -FallbackName 'CommonLibSF'
        $sharedSha = Get-GitHeadSha -Directory $sharedRoot -FallbackName 'commonlib-shared'
        $buildDate = [DateTime]::UtcNow.ToString('d MMMM yyyy', [Globalization.CultureInfo]::InvariantCulture)
        $spdlogDesc = if ($spdlogHasFullSource) { "spdlog $spdlogVersion sources" } else { "spdlog $spdlogVersion headers" }

        $buildTxt = @"
OSF Identity $version  |  Release source  |  $buildDate

This snapshot contains the source for the framework DLL in the main file.
SHA-256 of that DLL:
$builtDllHash

Build paths, timestamps and debug metadata can change the binary hash.

Use Windows x64, Visual Studio C++ Build Tools with C++23 and Windows SDK,
Xmake 3.x and PowerShell 7. Extract into a short, clean path. In that path
use a fresh PowerShell session and run:

  pwsh -NoProfile -File .\tools\build-release.ps1 -SkipVerify

Outputs are written under dist/ (Main ZIP, Optional Example Pack ZIP, Optional
Pack Maker ZIP, Source ZIP, and SHA256SUMS). Xmake resolves packages and may need
network access.
This snapshot builds the release target only; the private game harness,
optional developer targets, and test fixtures are omitted. Xmake may warn
about missing files for those optional targets.

OSF Identity by ozooma10. See LICENSE for GPL version 3.
CommonLibSF $clsfSha
commonlib-shared $sharedSha
See each lib directory for license text and exceptions.
ThirdParty contains Glaze $glazeVersion headers and $spdlogDesc with
their notices for reference. Xmake fetches these packages separately.
"@
        Write-Utf8File -Path (Join-Path $sourceStage 'BUILD.txt') -Content ($buildTxt.TrimEnd("`r", "`n") + "`n")

        $sourceEntries = New-DeterministicZip -StageRoot $sourceStage -ZipPath $sourceZipPath -AllowedOutRoot $outRoot

        $sourceNames = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($entry in $sourceEntries) {
            [void]$sourceNames.Add($entry.EntryName)
            if ($entry.EntryName -match '(^|/)(\.git|\.github|\.vs|\.xmake|build|dist|tmp|fixtures)/') {
                throw "Disallowed directory leaked into source archive: $($entry.EntryName)"
            }
            if ($entry.EntryName -match '\.(dll|pdb|exe|lib|obj)$') {
                throw "Disallowed binary leaked into source archive: $($entry.EntryName)"
            }
        }
        foreach ($required in @(
            'BUILD.txt',
            'LICENSE',
            'xmake.lua',
            'src/main.cpp',
            'docs/AUTHOR_GUIDE.md',
            'docs/TROUBLESHOOTING.md',
            'tools/build-release.ps1',
            'tools/pack-maker/build.py',
            'tools/pack-maker/OSF-Identity-Pack-Maker.html',
            'tools/pack-maker/osf-pack-maker.ps1',
            'packaging/branding/osf-identity-emblem.svg',
            "packaging/licenses/glaze-$glazeVersion-LICENSE.txt",
            "packaging/licenses/spdlog-$spdlogVersion-LICENSE.txt",
            'lib/commonlibsf/xmake.lua',
            'lib/commonlibsf/lib/commonlib-shared/xmake.lua',
            "ThirdParty/glaze-$glazeVersion/LICENSE",
            "ThirdParty/glaze-$glazeVersion/include/glaze/glaze.hpp",
            "ThirdParty/spdlog-$spdlogVersion/LICENSE",
            "ThirdParty/spdlog-$spdlogVersion/include/spdlog/spdlog.h"
        )) {
            if (-not $sourceNames.Contains($required)) {
                throw "Required file missing from source archive: $required"
            }
        }

        $releaseArchives.Add([PSCustomObject]@{
            Kind = 'source'
            Path = $sourceZipPath
            Size = (Get-Item -LiteralPath $sourceZipPath).Length
            Sha256 = (Get-FileHash -LiteralPath $sourceZipPath -Algorithm SHA256).Hash.ToUpperInvariant()
        })
    }

    # Write combined SHA256SUMS for the release archives produced in this run.
    $checksumPath = Join-Path $outRoot "OSF-Identity-$version-SHA256SUMS.txt"
    Assert-UnderPath -Path $checksumPath -AllowedRoot $outRoot -Label 'output directory'
    $checksumLines = @($releaseArchives | Sort-Object { [IO.Path]::GetFileName($_.Path) } | ForEach-Object {
        "$($_.Sha256)  $([IO.Path]::GetFileName($_.Path))"
    })
    Write-Utf8File -Path $checksumPath -Content (($checksumLines -join "`n") + "`n")

    Write-Host "[release] OSF Identity $version (dll sha256=$builtDllHash)" -ForegroundColor Green
    foreach ($item in $releaseArchives) {
        Write-Host "[release][$($item.Kind)] $($item.Path) (bytes=$($item.Size) sha256=$($item.Sha256))" -ForegroundColor Green
    }
    Write-Host "[release][checksums] $checksumPath" -ForegroundColor Green
    if ($privatePdbCopy) {
        Write-Host "[release][pdb-private] $privatePdbCopy" -ForegroundColor DarkGray
    }
}
finally {
    $env:XSE_SF_MODS_PATH = $savedModsPath
    $env:XSE_SF_GAME_PATH = $savedGamePath
    Pop-Location
}
