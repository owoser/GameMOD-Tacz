#Requires -Version 7.0
[CmdletBinding()]
param(
    [string]$LeviLaminaRepo,
    [switch]$StageOnly,
    [switch]$Diagnostics,
    [ValidateRange(1, 64)][int]$Jobs = 8
)

$ErrorActionPreference = 'Stop'
$commit = '0d0ff626563c86a0f7d69a0c39e060c9fa0ecebf'
$stage = Join-Path $PSScriptRoot '.stage'
$source = Join-Path $stage "HologramLib-$commit"
$patch = Join-Path $PSScriptRoot 'native-preview-v26.60.8.patch'
$protocolName = 'bedrock-protocol-0.4.6-windows-x86_64-msvc2022'
$protocol = Join-Path $stage $protocolName

function Get-PinnedFile([string]$Uri, [string]$Path, [string]$Sha256) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) {
        $partial = "$Path.partial"
        Invoke-WebRequest -Uri $Uri -OutFile $partial
        if ((Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash -ne $Sha256) {
            throw "SHA-256 mismatch for $partial; not using it"
        }
        Move-Item -LiteralPath $partial -Destination $Path
    }
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Sha256) {
        throw "SHA-256 mismatch for $Path; not using it"
    }
}

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}

New-Item -ItemType Directory -Path $stage -Force | Out-Null
$sourceArchive = Join-Path $stage 'hologramlib-v26.60.8.tar.gz'
Get-PinnedFile "https://codeload.github.com/Ieckseyr/HologramLib/tar.gz/$commit" $sourceArchive `
    'A0D884286EAB81A5D06329E1C315B31D748CD668966D2083C2F7FE99D2518807'
$protocolArchive = Join-Path $stage "$protocolName.zip"
Get-PinnedFile "https://github.com/EndstoneMC/bedrock-protocol/releases/download/v0.4.6/$protocolName.zip" $protocolArchive `
    '45341E55DEBA6E392CC61D4519A205A7C52EBA4A36CF3BCA1C9689DB4F1F2AE9'

if (!(Test-Path -LiteralPath (Join-Path $source 'xmake.lua'))) {
    Invoke-Checked 'tar.exe' @('-xzf', $sourceArchive, '-C', $stage)
}
if (!(Test-Path -LiteralPath (Join-Path $protocol 'lib/bedrock_protocol.lib'))) {
    Invoke-Checked 'tar.exe' @('-xf', $protocolArchive, '-C', $stage)
}

# Run outside the GameMOD git root so git apply cannot filter upstream paths.
$oldGitCeiling = $env:GIT_CEILING_DIRECTORIES
try {
    $env:GIT_CEILING_DIRECTORIES = $stage
    & git -c core.autocrlf=false -C $source apply --reverse --check $patch 2>$null
    if ($LASTEXITCODE -ne 0) {
        Invoke-Checked 'git' @('-c', 'core.autocrlf=false', '-C', $source, 'apply', '--check', $patch)
        Invoke-Checked 'git' @('-c', 'core.autocrlf=false', '-C', $source, 'apply', $patch)
    }
} finally {
    $env:GIT_CEILING_DIRECTORIES = $oldGitCeiling
}
Write-Output "Patched source: $source"
if ($StageOnly) { return }

$oldLocation = Get-Location
$oldProtocol = $env:HOLO_PROTOCOL_DIR
$oldRepo = $env:HOLO_REPO_DIR
$oldProject = $env:XMAKE_PROJECT_DIR
try {
    $env:HOLO_PROTOCOL_DIR = $protocol
    if ($LeviLaminaRepo) { $env:HOLO_REPO_DIR = (Resolve-Path -LiteralPath $LeviLaminaRepo).Path }
    $env:XMAKE_PROJECT_DIR = $source
    Set-Location -LiteralPath $source
    $diag = if ($Diagnostics) { 'y' } else { 'n' }
    Invoke-Checked 'xmake' @('f', '-P', $source, '-o', (Join-Path $source 'build'), '-a', 'x64', '-p', 'windows', '-m', 'release', '--target_type=server', "--holo_diag=$diag", '-y')
    Invoke-Checked 'xmake' @('build', '-P', $source, '-j', "$Jobs", '-y', 'HologramLib')
} finally {
    Set-Location -LiteralPath $oldLocation.Path
    $env:XMAKE_PROJECT_DIR = $oldProject
    $env:HOLO_PROTOCOL_DIR = $oldProtocol
    $env:HOLO_REPO_DIR = $oldRepo
}

# The upstream deployment rule copies target output to the isolated source root.
# Do not use modpacker's auto-generated archive manifest (its git-derived version can be 0.0.0).
$binary = Join-Path $source 'HologramLib.dll'
if (!(Test-Path -LiteralPath $binary -PathType Leaf)) { throw "Expected build output missing: $binary" }
Write-Output "HologramLib entry: $binary"
Get-FileHash -LiteralPath $binary -Algorithm SHA256
