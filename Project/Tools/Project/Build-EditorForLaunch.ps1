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
# 既存SDKとの互換性のため、起動専用の引数はこの入口で追加する。
& (Join-Path $PSScriptRoot 'Build-Game.ps1') @PSBoundParameters -EditorOnly
exit $LASTEXITCODE
