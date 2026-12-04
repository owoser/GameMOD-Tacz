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
    $SourceDir = Join-Path $repoRoot "bin\GameMOD-Tacz"
}

$bedd = Resolve-BeDDExe -Explicit $BeDDExe
$serverDir = (& $bedd server path $ServerName | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $serverDir -or -not (Test-Path $serverDir)) {
    throw "BeDD managed server '$ServerName' not found. Run 'BeDD.exe server init $ServerName ...' first."
}

if (-not (Test-Path $SourceDir)) {
    throw "Build output directory not found: $SourceDir. Build the plugin first (xmake)."
}

$dllPath = Join-Path $SourceDir "GameMOD-Tacz.dll"
$manifestPath = Join-Path $SourceDir "manifest.json"
if (-not (Test-Path $dllPath)) {
    throw "Missing GameMOD-Tacz.dll in $SourceDir. Build the plugin first."
}
if (-not (Test-Path $manifestPath)) {
    throw "Missing manifest.json in $SourceDir. Build the plugin first."
}

# Check if target BeDD server is currently running
$psRaw = (& $bedd ps --json | Out-String).Trim()
if ($LASTEXITCODE -eq 0 -and $psRaw) {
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

$targetModDir = Join-Path $serverDir "mods\GameMOD-Tacz"
if ($Clean -and (Test-Path $targetModDir)) {
    Write-Host "Cleaning existing mod directory: $targetModDir"
    Remove-Item -Path $targetModDir -Recurse -Force
}

New-Item -ItemType Directory -Force -Path $targetModDir | Out-Null

$files = Get-ChildItem -Path $SourceDir -Force
foreach ($item in $files) {
    $dest = Join-Path $targetModDir $item.Name
    Copy-Item -Path $item.FullName -Destination $dest -Recurse -Force
}

Write-Host "Deployed GameMOD-Tacz -> $targetModDir"
Get-ChildItem -Path $targetModDir | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
