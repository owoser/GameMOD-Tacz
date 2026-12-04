#Requires -Version 7.0
[CmdletBinding(DefaultParameterSetName = 'Stage')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Stage')][string]$ServerDll,
    [Parameter(Mandatory, ParameterSetName = 'Stage')][string]$ClientDll,
    [Parameter(Mandatory, ParameterSetName = 'Restore')][switch]$Restore,
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]*$')][string]$BackupName,
    [ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]*-e2e$')][string]$ServerName = 'tacz-e2e',
    [ValidateRange(1, 32)][int]$Slot = 1,
    [Parameter(ParameterSetName = 'Stage')][switch]$ValidateOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$exe = $env:BEDD_EXE
if (!$exe) { $exe = Join-Path $env:LOCALAPPDATA 'Programs/BeDD/BeDD.exe' }
if (!$env:BEDD_INSTANCES_DIR) { throw 'Set BEDD_INSTANCES_DIR to a dedicated BeDD clone root.' }

function Get-BeDDJson([string[]]$Arguments) {
    $raw = & $exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "BeDD $($Arguments[0]) failed; inspect the isolated installation." }
    $raw | Out-String | ConvertFrom-Json
}

function Get-RegularPath([string]$Path, [switch]$Directory) {
    $item = Get-Item -LiteralPath $Path -Force
    if (($item -is [IO.DirectoryInfo]) -ne $Directory.IsPresent) { throw "Unexpected file type: $Path" }
    for ($current = $item; $null -ne $current;) {
        if ($current.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Reparse points are not allowed in E2E deployment paths: $($current.FullName)"
        }
        $current = if ($current -is [IO.DirectoryInfo]) { $current.Parent } else { $current.Directory }
    }
    $item.FullName
}

function Assert-Marker([string]$Root) {
    $marker = Get-RegularPath (Join-Path $Root '.gamemod-native-e2e')
    if (([IO.File]::ReadAllText($marker)).Trim() -cne 'GameMOD-TaCZ native E2E') {
        throw "Missing dedicated native E2E marker at $Root. Do not use a production installation."
    }
}

function Get-TargetDll([string]$Root, [string]$Platform) {
    $mods = Join-Path $Root 'mods'
    $llManifest = Get-RegularPath (Join-Path $mods 'LeviLamina/manifest.json')
    $manifest = Get-RegularPath (Join-Path $mods 'tacz/manifest.json')
    $info = [IO.File]::ReadAllText($manifest) | ConvertFrom-Json
    if ($info.name -cne 'tacz' -or $info.entry -cne 'tacz.dll' -or $info.platform -cne $Platform -or
        $info.version -cne '1.2.0-beta.1' -or
        ([IO.File]::ReadAllText($llManifest) | ConvertFrom-Json).version -cne '26.60.13') {
        throw "Expected LeviLamina 26.60.13 and TaCZ 1.2.0-beta.1 ($Platform) at $Root."
    }
    Get-RegularPath (Join-Path $mods 'tacz/tacz.dll')
}

function Install-File([string]$Source, [string]$Destination) {
    # Replace via same-directory rename, never write through a clone's hard link.
    $temporary = Join-Path (Split-Path -Parent $Destination) ('.gamemod-native-' + [Guid]::NewGuid().ToString('N') + '.tmp')
    [IO.File]::Copy($Source, $temporary, $false)
    try {
        [IO.File]::Move($temporary, $Destination, $true)
    } finally {
        if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
}

$server = @(Get-BeDDJson @('server', 'list', '--json') | Where-Object { $_.name -ceq $ServerName })
$client = @(Get-BeDDJson @('instance', 'list', '--json') | Where-Object { $_.slot -eq $Slot -and $_.gameVersion -ceq '1.26.60.05' })
if ($server.Count -ne 1 -or $client.Count -ne 1 -or $server[0].running -or $server[0].loopbackOnly -ne $true -or
    @($client[0].running).Count -ne 0 -or $client[0].modVersion -cne '0.4.0') {
    throw 'Stop the isolated loopback server and BeDD 0.4.0 client clone first. This script will not stop processes.'
}
$serverRoot = Get-RegularPath $server[0].dir -Directory
$clientRoot = Get-RegularPath $client[0].dir -Directory
$cloneRoot = Get-RegularPath $env:BEDD_INSTANCES_DIR -Directory
if (![string]::Equals((Split-Path -Parent $clientRoot), $cloneRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The designated client must be a child of BEDD_INSTANCES_DIR.'
}
Assert-Marker $serverRoot
Assert-Marker $clientRoot
$properties = [IO.File]::ReadAllText((Get-RegularPath (Join-Path $serverRoot 'server.properties')))
foreach ($expected in @('server-ip=127\.0\.0\.1', 'enable-lan-visibility=false', 'online-mode=false',
    'server-udp-ports=127\.0\.0\.1:\d+-\d+:\d+-\d+')) {
    if ($properties -cnotmatch "(?m)^$expected\s*$") { throw 'Expected a disposable BDS loopback NetherNet server.' }
}
$serverTarget = Get-TargetDll $serverRoot 'server'
$clientTarget = Get-TargetDll $clientRoot 'client'
$backupParent = Join-Path $PSScriptRoot '../../../compat/tacz/.stage'
New-Item -ItemType Directory -Force -Path $backupParent | Out-Null
$backupRoot = Join-Path (Get-RegularPath $backupParent -Directory) "e2e-backup-$BackupName"

if ($Restore) {
    $backupRoot = Get-RegularPath $backupRoot -Directory
    $record = [IO.File]::ReadAllText((Get-RegularPath (Join-Path $backupRoot 'targets.json'))) | ConvertFrom-Json
    if ($record.server -cne $serverTarget -or $record.client -cne $clientTarget) { throw 'Backup targets differ from the selected test installations.' }
    $serverBackup = Get-RegularPath (Join-Path $backupRoot 'server.dll')
    $clientBackup = Get-RegularPath (Join-Path $backupRoot 'client.dll')
    if ((Get-FileHash -LiteralPath $serverBackup).Hash -cne $record.serverOriginalHash -or
        (Get-FileHash -LiteralPath $clientBackup).Hash -cne $record.clientOriginalHash) { throw 'The original backup did not pass SHA-256 verification.' }
    Install-File $serverBackup $serverTarget
    Install-File $clientBackup $clientTarget
    Write-Output 'Restored original TaCZ DLLs in both E2E installations.'
    return
}

$serverSource = Get-RegularPath $ServerDll
$clientSource = Get-RegularPath $ClientDll
$serverHash = (Get-FileHash -LiteralPath $serverSource).Hash
$clientHash = (Get-FileHash -LiteralPath $clientSource).Hash
$serverOriginalHash = (Get-FileHash -LiteralPath $serverTarget).Hash
$clientOriginalHash = (Get-FileHash -LiteralPath $clientTarget).Hash
if ($serverHash -ceq $clientHash -or $serverHash -ceq $serverOriginalHash -or $clientHash -ceq $clientOriginalHash) {
    throw 'Supply distinct paired build outputs that differ from the currently installed test DLLs.'
}
if (Test-Path -LiteralPath $backupRoot) { throw "Backup $BackupName exists. Choose a different name." }
if ($ValidateOnly) {
    [pscustomobject]@{ ServerSha256 = $serverHash; ClientSha256 = $clientHash; BackupName = $BackupName; Installed = $false }
    return
}
New-Item -ItemType Directory -Path $backupRoot | Out-Null
$serverBackup = Join-Path $backupRoot 'server.dll'
$clientBackup = Join-Path $backupRoot 'client.dll'
[IO.File]::Copy($serverTarget, $serverBackup, $false)
[IO.File]::Copy($clientTarget, $clientBackup, $false)
$record = @{ server = $serverTarget; client = $clientTarget; serverOriginalHash = $serverOriginalHash;
    clientOriginalHash = $clientOriginalHash; serverHash = $serverHash; clientHash = $clientHash }
$record | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $backupRoot 'targets.json')
try {
    Install-File $serverSource $serverTarget
    Install-File $clientSource $clientTarget
    if ((Get-FileHash -LiteralPath $serverTarget).Hash -cne $serverHash -or
        (Get-FileHash -LiteralPath $clientTarget).Hash -cne $clientHash) { throw 'Installed DLLs did not match build hashes.' }
} catch {
    Install-File $serverBackup $serverTarget
    Install-File $clientBackup $clientTarget
    throw
}
[pscustomobject]@{ ServerSha256 = $serverHash; ClientSha256 = $clientHash; BackupName = $BackupName }
