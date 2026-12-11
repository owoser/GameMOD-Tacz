param(
    [switch]$ValidateOnly,
    [switch]$PackageOnly,
    [switch]$StampBuildTime,
    [ValidateSet('all', 'server', 'client')]
    [string]$Side = 'all'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = [IO.Path]::GetFullPath((Split-Path $PSScriptRoot -Parent))
$versionPath = Join-Path $root 'version.json'
$lipPath = Join-Path $root 'lip.toml'
$release = Get-Content -LiteralPath $versionPath -Raw | ConvertFrom-Json

$parts = $release.leviLaminaVersion -split '\.'
if ($parts.Count -ne 3 -or $release.leviLaminaVersion -notmatch '^\d+\.\d+\.\d+$' -or
    ($release.revision -isnot [int] -and $release.revision -isnot [long]) -or
    $release.revision -lt 1 -or $release.revision -gt 999) {
    throw 'Expected a three-part LL version and integer release revision 1..999'
}

$baseVersion = "$($parts[0]).$($parts[1]).$([int]$parts[2] * 1000 + $release.revision)"
$prereleaseProperty = $release.PSObject.Properties['prerelease']
if ($StampBuildTime) {
    if ($ValidateOnly -or $PackageOnly) {
        throw '-StampBuildTime cannot be combined with -ValidateOnly or -PackageOnly'
    }
    $stamp = Get-Date -Format 'yyyyMMddHHmm'
    $currentPre = if ($null -ne $prereleaseProperty -and $prereleaseProperty.Value -is [string]) { $prereleaseProperty.Value } else { '' }
    $prefix = if ($currentPre -match '\A([0-9A-Za-z]+(?:-[0-9A-Za-z]+)*?)-\d{12}\z') {
        $Matches[1]
    } elseif ($currentPre.Length -gt 0) {
        $currentPre
    } else {
        'beta2'
    }
    $newPre = "$prefix-$stamp"
    $newVer = "$baseVersion-$newPre"
    $release.prerelease = $newPre
    $release.version = $newVer
    $utf8NoBom = [System.Text.UTF8Encoding]::new($false)
    $versionJson = @"
{
  "version": "$newVer",
  "leviLaminaVersion": "$($release.leviLaminaVersion)",
  "revision": $($release.revision),
  "prerelease": "$newPre"
}
"@
    [IO.File]::WriteAllText($versionPath, $versionJson.Replace("`r`n", "`n") + "`n", $utf8NoBom)
    $lipRaw = Get-Content -LiteralPath $lipPath -Raw
    $lipUpdated = [regex]::Replace($lipRaw, '(?m)^version\s*=\s*"[^"]+"', "version = `"$newVer`"", 1)
    if ($lipUpdated -ceq $lipRaw -and $lipRaw -notmatch "(?m)^version\s*=\s*`"$([regex]::Escape($newVer))`"") {
        throw 'Failed to update version field in lip.toml'
    }
    [IO.File]::WriteAllText($lipPath, $lipUpdated, $utf8NoBom)
    $release = Get-Content -LiteralPath $versionPath -Raw | ConvertFrom-Json
    $prereleaseProperty = $release.PSObject.Properties['prerelease']
    Write-Host "Stamped live build version: v$newVer"
}

$expectedVersion = $baseVersion
if ($null -ne $prereleaseProperty) {
    $prerelease = $prereleaseProperty.Value
    if ($prerelease -isnot [string]) {
        throw 'Expected prerelease to be a string when present'
    }
    if ($prerelease.Length -gt 0) {
        # SemVer forbids empty identifiers and leading zeroes in numeric-only identifiers.
        if ($prerelease -cnotmatch '\A[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*\z' -or
            $prerelease -match '(?:\A|\.)0[0-9]+(?:\.|\z)') {
            throw "Invalid SemVer prerelease identifier: '$prerelease'"
        }
        $expectedVersion = "$baseVersion-$prerelease"
    }
}
if ($release.version -cne $expectedVersion) {
    throw "version.json mismatch: got '$($release.version)', expected '$expectedVersion'"
}

function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE"
    }
}

# Validate lip.toml format=4, version, logo, dependencies, and asset URLs via Python tomllib.
$lipCheckScript = @'
import pathlib, sys, tomllib

root = pathlib.Path(sys.argv[1])
expected_ver = sys.argv[2]
data = tomllib.loads((root / "lip.toml").read_text(encoding="utf-8"))
assert data.get("format") == 4, f"expected lip format=4, got {data.get('format')}"
assert data.get("id") == "github.com/owoser/Bedrock-Ops", f"unexpected lip id: {data.get('id')}"
assert data.get("version") == expected_ver, f"lip.toml version '{data.get('version')}' != version.json '{expected_ver}'"
info = data.get("info", {})
if "logo" in info:
    logo = info["logo"]
    assert isinstance(logo, str) and logo.startswith("https://"), f"expected an HTTPS lip info.logo, got {logo!r}"

variants = data.get("variants", {}).get("", [])
assert len(variants) == 2, f"expected 2 variants (server/client), got {len(variants)}"

for side in ("server", "client"):
    matched = [v for v in variants if v.get("side") == side and v.get("platform") == "win-x64"]
    assert len(matched) == 1, f"missing win-x64 {side} variant in lip.toml"
    deps = matched[0].get("deps", {})
    assert deps.get("github.com/LiteLDev/LeviLamina") == ">=26.60.14 <26.61.0", f"unexpected {side} LL dep: {deps}"
    assert deps.get("github.com/MRUIAW/TACZ-Bedrock") == ">=1.2.0-beta.2 <2.0.0", f"unexpected {side} TaCZ dep: {deps}"
    assets = matched[0].get("assets", [])
    assert len(assets) == 1, f"expected 1 asset entry for {side}"
    ext = "mcmod" if side == "client" else "zip"
    expected_type = "mcmod" if side == "client" else "zip"
    assert assets[0].get("type") == expected_type, f"unexpected {side} asset type: {assets[0].get('type')}"
    expected_url = f"https://{{{{id}}}}/releases/download/v{{{{version}}}}/BedrockOps-{side}-v{{{{version}}}}.{ext}"
    assert assets[0].get("urls", [None])[0] == expected_url, f"unexpected {side} asset url: {assets[0].get('urls')}"
print("lip.toml validation OK")
'@

$lipCheckScript | & python - $root $release.version
if ($LASTEXITCODE -ne 0) {
    throw 'lip.toml validation failed'
}

Write-Host "Release metadata validated: v$($release.version), LL $($release.leviLaminaVersion)"
if ($ValidateOnly) { return }

Add-Type -AssemblyName System.IO.Compression

function Remove-ScopedItem([string]$Path, [string]$Parent) {
    $target = [IO.Path]::GetFullPath($Path).TrimEnd([char[]]@([char]92, [char]47))
    $expectedParent = [IO.Path]::GetFullPath($Parent).TrimEnd([char[]]@([char]92, [char]47))
    if (-not [string]::Equals([IO.Path]::GetDirectoryName($target), $expectedParent, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove an item outside $expectedParent"
    }
    if (Test-Path -LiteralPath $target) {
        if ((Get-Item -LiteralPath $target -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to remove a directory link: $target"
        }
        Remove-Item -LiteralPath $target -Recurse -Force
    }
}

function New-DeterministicZip([string]$StageRoot, [string]$Destination) {
    $base = [IO.Path]::GetFullPath($StageRoot).TrimEnd([char[]]@([char]92, [char]47)) + [IO.Path]::DirectorySeparatorChar
    if (Test-Path -LiteralPath $Destination) {
        Remove-Item -LiteralPath $Destination -Force
    }
    $output = [IO.File]::Open($Destination, [IO.FileMode]::CreateNew)
    $archive = $null
    try {
        $archive = [IO.Compression.ZipArchive]::new($output, [IO.Compression.ZipArchiveMode]::Create, $false)
        foreach ($file in (Get-ChildItem -LiteralPath $StageRoot -Recurse -File | Sort-Object FullName)) {
            $entryName = $file.FullName.Substring($base.Length).Replace([char]92, [char]47)
            $entry = $archive.CreateEntry($entryName, [IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = [DateTimeOffset]'2000-01-01T00:00:00Z'
            $inStream = [IO.File]::OpenRead($file.FullName)
            try {
                $outStream = $entry.Open()
                try { $inStream.CopyTo($outStream) } finally { $outStream.Dispose() }
            } finally { $inStream.Dispose() }
        }
    } finally {
        if ($null -ne $archive) { $archive.Dispose() }
        $output.Dispose()
    }
}

$sides = if ($Side -eq 'all') { @('client', 'server') } else { @($Side) }
$distDir = Join-Path $root 'dist'
$tempParent = Join-Path $root 'build'
$tempRoot = Join-Path $tempParent ('.package-' + [Guid]::NewGuid().ToString('N'))

New-Item -ItemType Directory -Force $distDir | Out-Null
New-Item -ItemType Directory -Force $tempParent | Out-Null

# This script never bumps versions, tags, commits, pushes, or publishes a GitHub Release.
try {
    New-Item -ItemType Directory -Force $tempRoot | Out-Null
    $producedArchives = @()

    foreach ($currentSide in $sides) {
        if (-not $PackageOnly) {
            Invoke-Checked 'xmake' @('f', '-P', $root, '-p', 'windows', '-a', 'x64', '-m', 'release', "--target_type=$currentSide", '-y')
            Invoke-Checked 'xmake' @('build', '-P', $root, '-y')
        }

        $builtDir = Join-Path $root 'bin/BedrockOps'
        $builtManifestPath = Join-Path $builtDir 'manifest.json'
        if (-not (Test-Path -LiteralPath $builtManifestPath)) {
            throw "Missing built manifest for ${currentSide}: $builtManifestPath"
        }
        $builtManifest = Get-Content -LiteralPath $builtManifestPath -Raw | ConvertFrom-Json
        if ($builtManifest.version -ne $release.version -or $builtManifest.platform -ne $currentSide) {
            throw "Stale or mismatched $currentSide manifest (got version=$($builtManifest.version), platform=$($builtManifest.platform))"
        }

        # Mirror ServerListEnhancer's packaging contract:
        # - Client (.mcmod): mod files sit directly at archive root (manifest.json, DLL, PDB, assets)
        #   so LeviLauncher and lip install the archive directly as mods/<manifest.name>/.
        # - Server (.zip): wrapped in a top-level BedrockOps/ folder matching lip.toml place rules.
        $stageRoot = Join-Path $tempRoot $currentSide
        $stageModDir = if ($currentSide -eq 'client') { $stageRoot } else { Join-Path $stageRoot 'BedrockOps' }
        New-Item -ItemType Directory -Force $stageModDir | Out-Null

        foreach ($item in (Get-ChildItem -LiteralPath $builtDir -Force)) {
            Copy-Item -LiteralPath $item.FullName -Destination (Join-Path $stageModDir $item.Name) -Recurse -Force
        }

        # Replace the mirror on each run. Copy-Item would otherwise merge stale files
        # and nest source directories inside pre-existing destination directories.
        $unpackedParent = Join-Path $distDir $currentSide
        $unpackedDir = Join-Path $unpackedParent 'BedrockOps'
        foreach ($parent in @($distDir, $unpackedParent)) {
            if ((Test-Path -LiteralPath $parent) -and
                ((Get-Item -LiteralPath $parent -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Refusing to replace an unpacked mirror through a directory link: $parent"
            }
        }
        Remove-ScopedItem $unpackedDir $unpackedParent
        New-Item -ItemType Directory -Force $unpackedDir | Out-Null
        foreach ($item in (Get-ChildItem -LiteralPath $stageModDir -Force)) {
            Copy-Item -LiteralPath $item.FullName -Destination (Join-Path $unpackedDir $item.Name) -Recurse -Force
        }

        $ext = if ($currentSide -eq 'client') { 'mcmod' } else { 'zip' }
        $archiveName = "BedrockOps-$currentSide-v$($release.version).$ext"
        $archivePath = Join-Path $distDir $archiveName
        # Only generated archives for the side being rebuilt; no recursion or cross-side cleanup.
        $versionPattern = '\d+\.\d+\.\d+(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?'
        $archivePattern = "\ABedrockOps-$currentSide-v$versionPattern\.$ext\z"
        foreach ($oldArchive in (Get-ChildItem -LiteralPath $distDir -File -Force -Filter "BedrockOps-$currentSide-v*.$ext")) {
            if ($oldArchive.Name -ine $archiveName -and $oldArchive.Name -match $archivePattern) {
                Remove-ScopedItem $oldArchive.FullName $distDir
            }
        }
        New-DeterministicZip $stageRoot $archivePath
        $producedArchives += $archiveName
    }

    $checksumLines = foreach ($name in $producedArchives) {
        $file = Join-Path $distDir $name
        $hash = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
        "$hash  $name"
    }
    $checksumLines | Set-Content -LiteralPath (Join-Path $distDir 'SHA256SUMS.txt') -Encoding ascii

    Write-Host 'Release artifacts packaged to dist/ (not committed or published):'
    Get-ChildItem -LiteralPath $distDir -File | Select-Object Name, Length | Format-Table -AutoSize
    $checksumLines
} finally {
    Remove-ScopedItem $tempRoot $tempParent
}
