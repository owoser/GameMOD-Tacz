# SPDX-License-Identifier: GPL-3.0-only
# Prepare a separate upstream checkout; never edits an existing checkout or deploys a mod.
[CmdletBinding()]
param(
    [ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]*$')]
    [string]$WorkName = 'provider',
    [switch]$WithSandboxIngress,
    [switch]$WithCombatPolicy,
    [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
$commit = '8309caa59e55cb800e0836d4c3ab8ab659b31143'
$sha256 = '166AA0F11887E2F404E0CCB5D303B563A98A30025022576E3DE9157690671267'
$stage = Join-Path $PSScriptRoot '.stage'
$source = Join-Path $stage $WorkName
$archive = Join-Path $stage "TACZ-Bedrock-$commit.tar.gz"
$patches = @(Join-Path $PSScriptRoot '0001-managed-refit-policy.patch')
if ($WithCombatPolicy) { $patches += Join-Path $PSScriptRoot '0002-native-combat-policy.patch' }
if ($WithCombatPolicy -or $WithSandboxIngress) {
    $patches += Join-Path $PSScriptRoot '0003-native-sandbox-ingress.patch'
}
$headers = @(@{ Staged = 'src/integration/GameModRefitPolicyAbi.h'; Public = 'RefitPolicyAbi.h' })
if ($WithCombatPolicy) {
    $headers += @{ Staged = 'src-server/server/GameModCombatPolicyAbi.h'; Public = 'CombatPolicyAbi.h' }
}
if (Test-Path -LiteralPath $source) { throw "Work directory already exists: $source. Use a new -WorkName." }
New-Item -ItemType Directory -Force $stage | Out-Null
if (!(Test-Path -LiteralPath $archive)) {
    curl.exe --fail --silent --show-error --location "https://codeload.github.com/MRUIAW/TACZ-Bedrock/tar.gz/$commit" --output $archive
    if ($LASTEXITCODE -ne 0) { throw 'Could not download the pinned TaCZ source archive.' }
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $sha256) {
    throw "The archive failed SHA-256 verification: $archive. No source was extracted."
}
New-Item -ItemType Directory $source | Out-Null
tar.exe -xf $archive -C $source --strip-components=1
if ($LASTEXITCODE -ne 0) { throw 'Could not extract the pinned TaCZ source archive.' }
Push-Location $source
try {
    # Isolate git apply from the enclosing GameMOD git worktree and its path prefix.
    git init --quiet
    if ($LASTEXITCODE -ne 0) { throw 'Could not initialize the staging repository.' }
    $applied = [System.Collections.Generic.Stack[string]]::new()
    try {
        foreach ($patch in $patches) {
            git -c core.autocrlf=false apply --check --whitespace=error $patch
            if ($LASTEXITCODE -ne 0) { throw "Patch does not apply cleanly: $patch" }
            git -c core.autocrlf=false apply --whitespace=error $patch
            if ($LASTEXITCODE -ne 0) { throw "Could not apply patch: $patch" }
            $applied.Push($patch)
        }
        foreach ($header in $headers) {
            $publicHeader = Join-Path $PSScriptRoot $header.Public
            if (([System.IO.File]::ReadAllText((Join-Path $source $header.Staged))).Replace("`r`n", "`n") -cne
                ([System.IO.File]::ReadAllText($publicHeader)).Replace("`r`n", "`n")) {
                throw "Patched and public ABI headers differ: $publicHeader"
            }
        }
    } finally {
        if ($CheckOnly) {
            while ($applied.Count) {
                $patch = $applied.Pop()
                git -c core.autocrlf=false apply --reverse --whitespace=error $patch
                if ($LASTEXITCODE -ne 0) { throw "Could not reverse patch in check-only checkout: $patch" }
            }
        }
    }
} finally {
    Pop-Location
}
Write-Output $source
