[CmdletBinding()]
param(
    [uri]$SiteOrigin = 'https://nexus-engine.nexus-engine-website.workers.dev',
    [string]$ReleaseRoot,
    [string]$LauncherOutput,
    [string]$LauncherSetup,
    [string]$PublishVersion,
    [switch]$LauncherOnly
)
$ErrorActionPreference = 'Stop'
$siteRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$repository = [IO.Path]::GetFullPath((Join-Path $siteRoot '../..'))
. (Join-Path $repository 'Project/Tools/Project/Release-Common.ps1')
if($SiteOrigin.Scheme -ne 'https' -or $SiteOrigin.UserInfo -or $SiteOrigin.AbsolutePath -ne '/' -or $SiteOrigin.Query -or $SiteOrigin.Fragment) { throw 'SiteOrigin must be the HTTPS origin only.' }
if(-not $ReleaseRoot) { $ReleaseRoot = Join-Path $repository 'Generated/EngineReleases' }
if(-not $LauncherOutput) { $LauncherOutput = Join-Path $repository ('Generated/LauncherDistribution/Website-' + [guid]::NewGuid().ToString('N')) }
$previousVersion = $env:NEXUS_PUBLISH_VERSION
$previousLauncherOnly = $env:NEXUS_PUBLISH_LAUNCHER_ONLY
$previousRoot = $env:NEXUS_RELEASE_ROOT
$previousSetup = $env:NEXUS_LAUNCHER_SETUP
$previousOrigin = $env:NEXUS_SITE_ORIGIN
$previousCloudflareToken = $env:CLOUDFLARE_API_TOKEN
$previousCloudflareAccount = $env:CLOUDFLARE_ACCOUNT_ID
Push-Location $siteRoot
try {
    Write-ReleaseStage 'Prepare website publication'
    if($LauncherOnly -and ($PublishVersion -or -not $LauncherSetup)) { throw 'LauncherOnly requires LauncherSetup and cannot be combined with PublishVersion.' }
    $env:NEXUS_PUBLISH_LAUNCHER_ONLY = if($LauncherOnly) { '1' } else { $null }
    # CI can supply its own credentials. Locally, use the encrypted Windows credential if configured.
    if (!$env:CLOUDFLARE_API_TOKEN -and $env:LOCALAPPDATA) {
        $credentialPath = Join-Path $env:LOCALAPPDATA 'NexusEngine/Release/CloudflareDeployment.xml'
        if (Test-Path -LiteralPath $credentialPath -PathType Leaf) {
            $credential = Import-Clixml -LiteralPath $credentialPath
            $env:CLOUDFLARE_ACCOUNT_ID = $credential.UserName
            $env:CLOUDFLARE_API_TOKEN = $credential.GetNetworkCredential().Password
        }
    }
    $env:NEXUS_PUBLISH_VERSION = $PublishVersion
    if(-not $LauncherSetup -and -not $PublishVersion) {
        Write-ReleaseStage 'Build Launcher installer'
        & (Join-Path $repository 'Project/Tools/Project/Build-Distribution.ps1') -CatalogUrl ([uri]::new($SiteOrigin, '/releases.json')) -OutputDirectory $LauncherOutput
        if($LASTEXITCODE -ne 0) { throw 'Installer build failed.' }
        $LauncherSetup = Join-Path $LauncherOutput 'Setup/launcherSetup.exe'
    }
    $env:NEXUS_RELEASE_ROOT = [IO.Path]::GetFullPath($ReleaseRoot)
    $env:NEXUS_LAUNCHER_SETUP = if ($LauncherSetup) { (Resolve-Path -LiteralPath $LauncherSetup).Path } else { $null }
    $env:NEXUS_SITE_ORIGIN = $SiteOrigin.AbsoluteUri
    Write-ReleaseStage 'Build and test website'
    & node scripts/build.mjs
    if($LASTEXITCODE -ne 0) { throw 'Website build failed.' }
    & node --test 'tests/*.test.mjs'
    if($LASTEXITCODE -ne 0) { throw 'Website tests failed.' }
    Write-ReleaseStage 'Publish assets to GitHub Releases'
    & node scripts/github-releases.mjs
    if($LASTEXITCODE -ne 0) { throw 'GitHub release publication failed.' }
    Write-ReleaseStage 'Generate public catalog'
    & node scripts/build.mjs
    if($LASTEXITCODE -ne 0) { throw 'Published catalog generation failed.' }
    Write-ReleaseStage 'Deploy website to Cloudflare'
    & node node_modules/wrangler/bin/wrangler.js deploy
    if($LASTEXITCODE -ne 0) { throw 'Website deployment failed.' }
    Write-ReleaseStage 'Verify public downloads'
    & node scripts/verify-public.mjs
    if($LASTEXITCODE -ne 0) { throw 'Public download verification failed.' }
    Write-Output "Published and verified: $($SiteOrigin.AbsoluteUri)"
} finally {
    $env:NEXUS_PUBLISH_VERSION = $previousVersion
    $env:NEXUS_PUBLISH_LAUNCHER_ONLY = $previousLauncherOnly
    $env:NEXUS_RELEASE_ROOT = $previousRoot
    $env:NEXUS_LAUNCHER_SETUP = $previousSetup
    $env:NEXUS_SITE_ORIGIN = $previousOrigin
    $env:CLOUDFLARE_API_TOKEN = $previousCloudflareToken
    $env:CLOUDFLARE_ACCOUNT_ID = $previousCloudflareAccount
    Pop-Location
}
