#Requires -Version 5.1
[CmdletBinding()]
param(
    [string]$ServerName = "tacz-e2e",
    [string]$SourceDir = "",
    [string]$BeDDExe = "",
    [switch]$Clean,
    [switch]$StopServerIfRunning
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($ServerName -notmatch '^[a-zA-Z0-9][a-zA-Z0-9_-]*-e2e$') {
    throw "Use a disposable BeDD server with an -e2e suffix."
}

function Resolve-BeDDExe {
    param([string]$Explicit)
    if ($Explicit) {
        if (-not (Test-Path $Explicit)) {
            throw "BeDD.exe not found at explicit path: $Explicit"
        }
        return (Resolve-Path $Explicit).Path
    }
    if ($env:BEDD_EXE -and (Test-Path $env:BEDD_EXE)) {
        return (Resolve-Path $env:BEDD_EXE).Path
    }
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA "Programs\BeDD\BeDD.exe"),
        "C:\Users\WLK-GAMES\AppData\Local\Programs\BeDD\BeDD.exe"
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate)) {
            return (Resolve-Path $candidate).Path
        }
    }
    $cmd = Get-Command "BeDD.exe" -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }
    throw "Could not locate BeDD.exe. Set -BeDDExe or BEDD_EXE environment variable."
}

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
if (-not $SourceDir) {
    $SourceDir = Join-Path $repoRoot "bin\BedrockOps"
}

$bedd = Resolve-BeDDExe -Explicit $BeDDExe
$serverDir = (& $bedd server path $ServerName | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $serverDir -or -not (Test-Path -LiteralPath $serverDir -PathType Container)) {
    throw "BeDD managed server '$ServerName' not found. Run 'BeDD.exe server init $ServerName ...' first."
}
$serverDir = (Resolve-Path -LiteralPath $serverDir).ProviderPath
$serverProperties = Get-Content -LiteralPath (Join-Path $serverDir 'server.properties') -Raw
if ($serverProperties -notmatch '(?m)^[^\S\r\n]*server-ip[^\S\r\n]*=[^\S\r\n]*127\.0\.0\.1[^\S\r\n]*\r?$') {
    throw "Use a dedicated BeDD server bound to 127.0.0.1."
}

if (-not (Test-Path $SourceDir)) {
    throw "Build output directory not found: $SourceDir. Build the plugin first (xmake)."
}

$dllPath = Join-Path $SourceDir "BedrockOps.dll"
$manifestPath = Join-Path $SourceDir "manifest.json"
if (-not (Test-Path $dllPath)) {
    throw "Missing BedrockOps.dll in $SourceDir. Build the plugin first."
}
if (-not (Test-Path $manifestPath)) {
    throw "Missing manifest.json in $SourceDir. Build the plugin first."
}
$sourceManifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
if ($sourceManifest.name -cne 'BedrockOps' -or $sourceManifest.platform -cne 'server') {
    throw "Expected a BedrockOps server build in $SourceDir."
}
$packs = @(
    @{ Kind = "behavior"; Name = "bedrockops_bp"; LegacyId = "4e81bca9-b419-5af3-b828-ede10e5e41c9" },
    @{ Kind = "resource"; Name = "bedrockops_rp"; LegacyId = "be0a2d2a-585f-502e-8753-012b8430f404" }
)
foreach ($pack in $packs) {
    $packManifest = Join-Path $SourceDir "$($pack.Kind)_packs\$($pack.Name)\manifest.json"
    $packId = (Get-Content -LiteralPath $packManifest -Raw | ConvertFrom-Json).header.uuid
    if ($packId -ne $pack.LegacyId) {
        throw "Unexpected pack UUID '$packId' in $packManifest; expected $($pack.LegacyId)."
    }
}

# Check if target BeDD server is currently running
$psRaw = (& $bedd ps --json | Out-String).Trim()
if ($LASTEXITCODE -ne 0) { throw "Cannot verify BeDD server is stopped (ps exit $LASTEXITCODE)." }
if ($psRaw) {
    $running = @($psRaw | ConvertFrom-Json)
    $match = $running | Where-Object {
        ($_.PSObject.Properties['kind'] -and $_.kind -eq 'server') -and (
            ($_.PSObject.Properties['name'] -and $_.name -eq $ServerName) -or
            ($_.PSObject.Properties['server'] -and $_.server -eq $ServerName) -or
            ($_.PSObject.Properties['label'] -and $_.label -eq $ServerName)
        )
    }
    if ($match) {
        if ($StopServerIfRunning) {
            Write-Host "Stopping running BeDD server '$ServerName' before deploying..."
            & $bedd server stop $ServerName
            if ($LASTEXITCODE -ne 0) {
                throw "Failed to stop running server '$ServerName' (exit $LASTEXITCODE)."
            }
        } else {
            throw "BeDD server '$ServerName' is currently running (DLL would be locked). Stop it first or pass -StopServerIfRunning."
        }
    }
}

$modsDir = Join-Path $serverDir 'mods'
$targetModDir = Join-Path $modsDir 'BedrockOps'
$legacyModDir = Join-Path $modsDir 'GameMOD-Tacz'
foreach ($dir in @($modsDir, $targetModDir, $legacyModDir)) {
    if ((Test-Path -LiteralPath $dir) -and (
        -not (Test-Path -LiteralPath $dir -PathType Container) -or
        ((Get-Item -LiteralPath $dir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)
    )) {
        throw "Refusing to deploy through a linked or non-directory mod path: $dir"
    }
}
if ($Clean -and (Test-Path -LiteralPath $targetModDir)) {
    Write-Host "Cleaning existing mod directory: $targetModDir"
    Remove-Item -LiteralPath $targetModDir -Recurse -Force
}

function Copy-DirectoryContents {
    param([string]$Source, [string]$Destination)
    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    foreach ($item in Get-ChildItem -LiteralPath $Source -Force) {
        $dest = Join-Path $Destination $item.Name
        # Merge by relative path at every level. Copy-Item -Recurse into
        # existing pack directories can leave new files under a nested copy.
        if ($item.PSIsContainer) {
            Copy-DirectoryContents -Source $item.FullName -Destination $dest
        } else {
            Copy-Item -LiteralPath $item.FullName -Destination $dest -Force
        }
    }
}

Copy-DirectoryContents -Source $SourceDir -Destination $targetModDir
if (Test-Path -LiteralPath $legacyModDir) {
    Write-Host "Removing retired mod directory: $legacyModDir"
    Remove-Item -LiteralPath $legacyModDir -Recurse -Force
}

# Retire manually installed copies by pack UUID, including directories with a
# previous name. Do not write replacement world entries: BeDD must exercise
# the loader's mod-owned BP/RP discovery.
$worldDir = Join-Path $serverDir "worlds\Bedrock level"
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
foreach ($pack in $packs) {
    $packRoot = "{0}_packs" -f $pack.Kind
    $manualCopies = @(
        foreach ($packParent in @((Join-Path $serverDir "development_$packRoot"), (Join-Path $serverDir $packRoot))) {
            if (-not (Test-Path -LiteralPath $packParent -PathType Container)) { continue }
            if ((Get-Item -LiteralPath $packParent -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Refusing to clean a linked pack directory: $packParent"
            }
            foreach ($candidate in Get-ChildItem -LiteralPath $packParent -Directory -Force) {
                $manifest = Join-Path $candidate.FullName 'manifest.json'
                if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) { continue }
                try {
                    $id = (Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json).header.uuid
                } catch {
                    continue # Do not remove an unidentified pack.
                }
                if ($id -ne $pack.LegacyId) { continue }
                if ($candidate.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                    throw "Refusing to clean a linked copy of the mod pack: $($candidate.FullName)"
                }
                $candidate.FullName
            }
        }
    )
    $worldList = Join-Path $worldDir "world_$packRoot.json"
    if (Test-Path -LiteralPath $worldList -PathType Leaf) {
        $raw = Get-Content -LiteralPath $worldList -Raw
        if ($raw -notmatch '^\s*\[') { throw "Expected a JSON array in $worldList" }
        # A nested reference preserves a one/zero-entry array in Windows PowerShell 5.1.
        $entries = @((ConvertFrom-Json ('{"packs":' + $raw + '}')).packs)
        $keep = @($entries | Where-Object {
            $null -eq $_ -or -not $_.PSObject.Properties['pack_id'] -or $_.pack_id -ne $pack.LegacyId
        })
        if ($keep.Count -ne $entries.Count) {
            foreach ($candidate in @((Join-Path $serverDir "worlds"), $worldDir, $worldList)) {
                if ((Get-Item -LiteralPath $candidate -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                    throw "Refusing to rewrite a linked world pack list: $candidate"
                }
            }
            [IO.File]::WriteAllText($worldList, (ConvertTo-Json -InputObject $keep -Depth 100), $utf8NoBom)
            Write-Host "Removed manual BedrockOps $($pack.Kind) pack entries: $worldList"
        }
    }
    foreach ($dir in $manualCopies) {
        Remove-Item -LiteralPath $dir -Recurse -Force
        Write-Host "Removed manual BedrockOps pack: $dir"
    }
}

Write-Host "Deployed BedrockOps -> $targetModDir"
Get-ChildItem -Path $targetModDir | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
