param(
    [Parameter(Mandatory=$true)][string]$ProjectFile,
    [Parameter(Mandatory=$true)][string]$EngineManifest,
    [ValidateSet('Editor')][string]$Kind = 'Editor',
    [ValidateSet('Debug','Develop','Release')][string]$Configuration = 'Debug',
    [ValidateSet('Standard','NativeLivePatch')][string]$BuildProfile = 'Standard',
    [string]$LivePPDirectory = '',
    [switch]$Rebuild,
    [switch]$RebuildManaged
)
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'Build-Game.ps1') @PSBoundParameters -EditorOnly
exit $LASTEXITCODE
