param(
    [switch]$ValidateOnly,
    [switch]$PackageOnly,
    [ValidateSet('all', 'server', 'client')]
    [string]$Side = 'all'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = [IO.Path]::GetFullPath((Split-Path $PSScriptRoot -Parent))
$release = Get-Content -LiteralPath (Join-Path $root 'version.json') -Raw | ConvertFrom-Json

$parts = $release.leviLaminaVersion -split '\.'
if ($parts.Count -ne 3 -or $release.leviLaminaVersion -notmatch '^\d+\.\d+\.\d+$' -or
    ($release.revision -isnot [int] -and $release.revision -isnot [long]) -or
    $release.revision -lt 1 -or $release.revision -gt 999) {
    throw 'Expected a three-part LL version and integer release revision 1..999'
}

$expectedVersion = "$($parts[0]).$($parts[1]).$([int]$parts[2] * 1000 + $release.revision)"
if ($release.version -ne $expectedVersion) {
    throw "version.json mismatch: got '$($release.version)', expected '$expectedVersion'"
}

function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE"
    }
}

# Validate lip.toml format=4, version, dependencies, and asset URLs via Python tomllib.
$lipCheckScript = @'
import pathlib, sys, tomllib

root = pathlib.Path(sys.argv[1])
expected_ver = sys.argv[2]
data = tomllib.loads((root / "lip.toml").read_text(encoding="utf-8"))
assert data.get("format") == 4, f"expected lip format=4, got {data.get('format')}"
assert data.get("id") == "github.com/owoser/GameMOD-Tacz", f"unexpected lip id: {data.get('id')}"
assert data.get("version") == expected_ver, f"lip.toml version '{data.get('version')}' != version.json '{expected_ver}'"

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
    expected_url = f"https://{{{{id}}}}/releases/download/v{{{{version}}}}/GameMOD-Tacz-{side}-v{{{{version}}}}.{ext}"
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

        $builtDir = Join-Path $root 'bin/GameMOD-Tacz'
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
        # - Server (.zip): wrapped in a top-level GameMOD-Tacz/ folder matching lip.toml place rules.
        $stageRoot = Join-Path $tempRoot $currentSide
        $stageModDir = if ($currentSide -eq 'client') { $stageRoot } else { Join-Path $stageRoot 'GameMOD-Tacz' }
        New-Item -ItemType Directory -Force $stageModDir | Out-Null

        foreach ($item in (Get-ChildItem -LiteralPath $builtDir -Force)) {
            Copy-Item -LiteralPath $item.FullName -Destination (Join-Path $stageModDir $item.Name) -Recurse -Force
        }

        # Keep unpacked staging mirror in dist/<side>/GameMOD-Tacz/ for quick local inspection/testing.
        $unpackedDir = Join-Path $distDir "$currentSide/GameMOD-Tacz"
        New-Item -ItemType Directory -Force $unpackedDir | Out-Null
        foreach ($item in (Get-ChildItem -LiteralPath $stageModDir -Force)) {
            Copy-Item -LiteralPath $item.FullName -Destination (Join-Path $unpackedDir $item.Name) -Recurse -Force
        }

        $ext = if ($currentSide -eq 'client') { 'mcmod' } else { 'zip' }
        $archiveName = "GameMOD-Tacz-$currentSide-v$($release.version).$ext"
        $archivePath = Join-Path $distDir $archiveName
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
