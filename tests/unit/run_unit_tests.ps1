#Requires -Version 5.1
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Resolve-ClangCl {
    $cmd = Get-Command clang-cl -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\LLVM*\LLVM\bin\clang-cl.exe'),
        'C:\Program Files\LLVM\bin\clang-cl.exe'
    )
    foreach ($pattern in $candidates) {
        $hit = Get-Item -Path $pattern -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1
        if ($hit) {
            return $hit.FullName
        }
    }
    throw 'Could not locate clang-cl.exe on PATH or standard LLVM directories.'
}

function Initialize-MsvcEnvironment {
    # If INCLUDE already contains vcruntime.h and LIB already has a Windows SDK ucrt/um path, keep it.
    $hasMsvcInclude = $false
    if ($env:INCLUDE) {
        foreach ($dir in ($env:INCLUDE -split ';')) {
            if ($dir -and (Test-Path (Join-Path $dir 'vcruntime.h'))) {
                $hasMsvcInclude = $true
                break
            }
        }
    }
    if ($hasMsvcInclude -and $env:LIB) {
        return
    }

    $pf86 = if (${env:ProgramFiles(x86)}) { ${env:ProgramFiles(x86)} } else { 'C:\Program Files (x86)' }
    $pf64 = if ($env:ProgramFiles) { $env:ProgramFiles } else { 'C:\Program Files' }

    $vcInstallRoot = $null
    $vswhere = Join-Path $pf86 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -all -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($vsPath -and (Test-Path (Join-Path $vsPath 'VC\Tools\MSVC'))) {
            $vcInstallRoot = $vsPath.Trim()
        }
    }

    if (-not $vcInstallRoot) {
        $scanPatterns = @(
            (Join-Path $pf64 'Microsoft Visual Studio\*\*\VC\Tools\MSVC'),
            (Join-Path $pf86 'Microsoft Visual Studio\*\*\VC\Tools\MSVC')
        )
        foreach ($pat in $scanPatterns) {
            $hit = Get-Item -Path $pat -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1
            if ($hit) {
                $vcInstallRoot = Split-Path (Split-Path (Split-Path $hit.FullName -Parent) -Parent) -Parent
                break
            }
        }
    }

    if (-not $vcInstallRoot) {
        throw 'Could not locate Visual Studio / MSVC Build Tools installation.'
    }

    $msvcDir = Get-ChildItem -Path (Join-Path $vcInstallRoot 'VC\Tools\MSVC') -Directory |
        Sort-Object Name -Descending |
        Select-Object -First 1
    if (-not $msvcDir) {
        throw "No MSVC toolset found under $vcInstallRoot\VC\Tools\MSVC"
    }

    $winKitsRoot = Join-Path $pf86 'Windows Kits\10'
    $sdkIncRoot = Join-Path $winKitsRoot 'Include'
    $sdkLibRoot = Join-Path $winKitsRoot 'Lib'
    if (-not (Test-Path $sdkIncRoot) -or -not (Test-Path $sdkLibRoot)) {
        throw "Windows 10/11 SDK not found under $winKitsRoot"
    }

    $sdkVer = Get-ChildItem -Path $sdkIncRoot -Directory |
        Where-Object {
            (Test-Path (Join-Path $_.FullName 'ucrt\stdio.h')) -and
            (Test-Path (Join-Path $sdkLibRoot "$($_.Name)\ucrt\x64\ucrt.lib")) -and
            (Test-Path (Join-Path $sdkLibRoot "$($_.Name)\um\x64\kernel32.lib"))
        } |
        Sort-Object Name -Descending |
        Select-Object -First 1
    if (-not $sdkVer) {
        throw "No complete Windows SDK (Include + Lib x64) found under $winKitsRoot"
    }

    $includePaths = @(
        (Join-Path $msvcDir.FullName 'include'),
        (Join-Path $sdkIncRoot "$($sdkVer.Name)\ucrt"),
        (Join-Path $sdkIncRoot "$($sdkVer.Name)\um"),
        (Join-Path $sdkIncRoot "$($sdkVer.Name)\shared")
    )
    $libPaths = @(
        (Join-Path $msvcDir.FullName 'lib\x64'),
        (Join-Path $sdkLibRoot "$($sdkVer.Name)\ucrt\x64"),
        (Join-Path $sdkLibRoot "$($sdkVer.Name)\um\x64")
    )

    $env:INCLUDE = ($includePaths -join ';') + $(if ($env:INCLUDE) { ';' + $env:INCLUDE } else { '' })
    $env:LIB = ($libPaths -join ';') + $(if ($env:LIB) { ';' + $env:LIB } else { '' })

    $msvcBin = Join-Path $msvcDir.FullName 'bin\Hostx64\x64'
    if (Test-Path $msvcBin) {
        $env:PATH = "$msvcBin;$env:PATH"
    }
}

function Find-XmakeNlohmannJson {
    param([string]$PackagesRoot)

    $root = Join-Path $PackagesRoot 'n\nlohmann_json'
    if (-not (Test-Path $root)) {
        throw "nlohmann_json xmake package cache not found under: $root"
    }

    $candidates = Get-ChildItem -Path $root -Directory |
        Sort-Object Name -Descending |
        ForEach-Object {
            Get-ChildItem -Path $_.FullName -Directory
        } |
        Where-Object { Test-Path (Join-Path $_.FullName 'include\nlohmann\json.hpp') }

    $selected = $candidates | Select-Object -First 1
    if (-not $selected) {
        throw "Could not find nlohmann/json.hpp under: $root"
    }
    return (Join-Path $selected.FullName 'include')
}

function Find-XmakeSqlite3 {
    param([string]$PackagesRoot)

    $root = Join-Path $PackagesRoot 's\sqlite3'
    if (-not (Test-Path $root)) {
        throw "sqlite3 xmake package cache not found under: $root"
    }

    $scored = @()
    foreach ($verDir in (Get-ChildItem -Path $root -Directory | Sort-Object Name -Descending)) {
        foreach ($hashDir in (Get-ChildItem -Path $verDir.FullName -Directory)) {
            $incPath = Join-Path $hashDir.FullName 'include'
            $libPath = Join-Path $hashDir.FullName 'lib\sqlite3.lib'
            if (-not (Test-Path (Join-Path $incPath 'sqlite3.h')) -or -not (Test-Path $libPath)) {
                continue
            }

            $score = 0
            $manifestPath = Join-Path $hashDir.FullName 'manifest.txt'
            if (Test-Path $manifestPath) {
                $manifest = Get-Content -Path $manifestPath -Raw
                if ($manifest -match 'plat\s*=\s*"windows"') { $score += 100 }
                if ($manifest -match 'arch\s*=\s*"x64"') { $score += 100 }
                if ($manifest -match 'runtimes\s*=\s*"MD"') { $score += 50 }
                if ($manifest -match 'toolchains\s*=\s*"clang-cl"') { $score += 20 }
                elseif ($manifest -match 'toolchains\s*=\s*"msvc"') { $score += 10 }
                if ($manifest -match 'shared\s*=\s*false') { $score += 5 }
            }

            $scored += [pscustomobject]@{
                Score   = $score
                Version = $verDir.Name
                Include = $incPath
                Lib     = $libPath
            }
        }
    }

    $best = $scored | Sort-Object -Property @{ Expression = 'Score'; Descending = $true }, @{ Expression = 'Version'; Descending = $true } | Select-Object -First 1
    if (-not $best) {
        throw "Could not find a Windows x64 sqlite3 package (include\sqlite3.h + lib\sqlite3.lib) under: $root"
    }
    return $best
}

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$packagesRoot = Join-Path $env:LOCALAPPDATA '.xmake\packages'

$clangCl = Resolve-ClangCl
Initialize-MsvcEnvironment

$nlohmannInc = Find-XmakeNlohmannJson -PackagesRoot $packagesRoot
$sqlitePkg = Find-XmakeSqlite3 -PackagesRoot $packagesRoot

$sources = @(
    (Join-Path $repoRoot 'tests\unit\test_core.cpp'),
    (Join-Path $repoRoot 'src\core\Base64.cpp'),
    (Join-Path $repoRoot 'src\core\Config.cpp'),
    (Join-Path $repoRoot 'src\mode\SpawnSelector.cpp'),
    (Join-Path $repoRoot 'src\mode\ObjectiveRules.cpp'),
    (Join-Path $repoRoot 'src\storage\JsonStorage.cpp'),
    (Join-Path $repoRoot 'src\storage\SqliteDb.cpp')
)

foreach ($src in $sources) {
    if (-not (Test-Path $src)) {
        throw "Required source file missing: $src"
    }
}

$tempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("gamemod-tacz-unit-" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tempDir -Force | Out-Null

$exitCode = 1
try {
    $testExe = Join-Path $tempDir 'test_core.exe'
    $objDirArg = "/Fo$tempDir\"
    $exeOutArg = "/Fe$testExe"

    $clangArgs = @(
        '/nologo',
        '/std:c++23preview',
        '/utf-8',
        '/W4',
        '/WX',
        '/EHs',
        '/MD',
        '/DNOMINMAX',
        "/I$(Join-Path $repoRoot 'src')",
        '/imsvc', $nlohmannInc,
        '/imsvc', $sqlitePkg.Include,
        $objDirArg,
        $exeOutArg
    ) + $sources + @(
        '/link',
        $sqlitePkg.Lib
    )

    Write-Host "[UnitTests] Compiler : $clangCl"
    Write-Host "[UnitTests] nlohmann : $nlohmannInc"
    Write-Host "[UnitTests] sqlite3  : $($sqlitePkg.Lib) (v$($sqlitePkg.Version))"
    Write-Host "[UnitTests] Building : $testExe"

    $compileOutput = & $clangCl @clangArgs 2>&1
    $compileExit = $LASTEXITCODE
    if ($compileOutput) {
        $compileOutput | ForEach-Object { Write-Host $_ }
    }
    if ($compileExit -ne 0) {
        Write-Host "[UnitTests] Compilation FAILED (exit code $compileExit)"
        exit $compileExit
    }

    Write-Host '[UnitTests] Running L0 unit test suite...'
    & $testExe
    $exitCode = $LASTEXITCODE
} finally {
    if (Test-Path $tempDir) {
        Remove-Item -Path $tempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

exit $exitCode
