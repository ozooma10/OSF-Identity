# Downloads the pinned tools that build-manager-menu.py needs to compile the menu SWFs.
# Point OSF_SCALEFORM_TOOLS at the destination folder afterwards.
[CmdletBinding()]
param([string]$Destination = (Join-Path (Split-Path $PSScriptRoot -Parent) 'build\scaleform-tools'))

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$flex = Join-Path $Destination 'flex'
$jdk = Join-Path $Destination 'temurin8'
$downloads = Join-Path $Destination '.downloads'
[void][IO.Directory]::CreateDirectory($downloads)

function Get-PinnedFile([string]$Url, [string]$Name, [string]$Sha256) {
    $path = Join-Path $downloads $Name
    if (-not (Test-Path -LiteralPath $path)) {
        & curl.exe -L --fail --silent --show-error --retry 3 -o $path $Url
        if ($LASTEXITCODE -ne 0) { throw "Download failed: $Url" }
    }
    $actual = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    if ($actual -ne $Sha256) {
        Remove-Item -LiteralPath $path
        throw "SHA-256 mismatch for ${Url}: expected $Sha256, got $actual"
    }
    $path
}

if (-not (Test-Path -LiteralPath (Join-Path $flex 'bin\mxmlc.bat'))) {
    $zip = Get-PinnedFile 'https://archive.apache.org/dist/flex/4.16.1/binaries/apache-flex-sdk-4.16.1-bin.zip' 'flex.zip' '757aa19299c8a9c8af0901c1ae35f97fa94b7af0b0a9abc2bab04fe61d756e8b'
    Expand-Archive -LiteralPath $zip -DestinationPath $flex -Force
}

$player = Join-Path $flex 'frameworks\libs\player\10.3\playerglobal.swc'
if (-not (Test-Path -LiteralPath $player)) {
    $swc = Get-PinnedFile 'https://raw.githubusercontent.com/nexussays/playerglobal/master/10.3/playerglobal.swc' 'playerglobal.swc' 'ba7573783a5b1754966721d163471e50675d52a7a3830de15d7707a08e606b7a'
    [void][IO.Directory]::CreateDirectory((Split-Path $player -Parent))
    Copy-Item -LiteralPath $swc -Destination $player
}

if (-not (Test-Path -LiteralPath (Join-Path $jdk 'bin\java.exe'))) {
    $zip = Get-PinnedFile 'https://github.com/adoptium/temurin8-binaries/releases/download/jdk8u462-b08/OpenJDK8U-jdk_x64_windows_hotspot_8u462b08.zip' 'temurin8.zip' 'c6c2d8e6c2cbf0b4ddb707e6edb9a00d8a7b04e9ed6dda7e62d43dc4d83d342c'
    $unpacked = Join-Path $downloads 'temurin8'
    Expand-Archive -LiteralPath $zip -DestinationPath $unpacked -Force
    Move-Item -LiteralPath (Get-ChildItem -LiteralPath $unpacked -Directory)[0].FullName -Destination $jdk
}

Remove-Item -LiteralPath $downloads -Recurse -Force
Write-Host "Scaleform tools ready: $Destination"
