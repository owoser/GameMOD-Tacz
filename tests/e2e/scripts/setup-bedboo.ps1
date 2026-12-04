#Requires -Version 5.1
[CmdletBinding()]
param(
    [string]$TargetDir = "",
    [string]$Registry = "https://registry.npmjs.org/"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if (-not $TargetDir) {
    $TargetDir = Join-Path $env:LOCALAPPDATA "BeDD\tools\bedboo"
}

$parentDir = Split-Path -Path $TargetDir -Parent
if (-not (Test-Path $parentDir)) {
    New-Item -ItemType Directory -Force -Path $parentDir | Out-Null
}

if (-not (Test-Path (Join-Path $TargetDir ".git"))) {
    Write-Host "Cloning LiteLDev/bedboo into $TargetDir ..."
    git clone --depth 1 https://github.com/LiteLDev/bedboo.git $TargetDir
    if ($LASTEXITCODE -ne 0) {
        throw "git clone failed with exit code $LASTEXITCODE"
    }
} else {
    Write-Host "bedboo repository already present at $TargetDir"
}

Push-Location $TargetDir
try {
    # Override registry explicitly so malformed user .npmrc entries do not break pnpm install
    $env:npm_config_registry = $Registry
    Write-Host "Running pnpm install --frozen-lockfile --registry=$Registry ..."
    pnpm install --frozen-lockfile --registry=$Registry
    if ($LASTEXITCODE -ne 0) {
        throw "pnpm install failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}

$entry = Join-Path $TargetDir "packages\bedboo\index.js"
if (-not (Test-Path $entry)) {
    throw "bedboo entrypoint missing after install: $entry"
}

Write-Host "bedboo ready at: $entry"
