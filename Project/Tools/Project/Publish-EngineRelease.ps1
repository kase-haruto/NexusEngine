[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Version,
    [Parameter(Mandatory=$true)][string]$ChangesFile,
    [switch]$PrepareOnly,
    [switch]$CheckOnly,
    [switch]$UpdateDraftNotes
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Release-Common.ps1')
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../..'))
$shell = (Get-Process -Id $PID).Path
$lock = $null
$transcriptStarted = $false
Push-Location $repository
try {
    Write-ReleaseStage 'Validate release inputs and check version conflicts'
    Assert-ReleaseVersion $Version
    $policy = Read-ReleaseJson (Join-Path $repository 'release-policy.json')
    if ($policy.distribution.provider -ne 'github-releases' -or $policy.hosting.mode -ne 'static-assets-only' -or $policy.cost.usageBasedBillingAllowed -or $policy.cost.paidPlanAllowed -or $policy.cost.r2Allowed) {
        throw 'This workflow requires the existing free static website + GitHub Releases policy.'
    }
    $releaseRoot = Join-Path $repository $policy.paths.releaseRoot
    [IO.Directory]::CreateDirectory($releaseRoot) | Out-Null
    # Keep the lock file; exclusivity is owned by this handle and released even on failure.
    $lock = [IO.File]::Open((Join-Path $releaseRoot '.release.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $catalogPath = Join-Path $repository $policy.paths.localCatalog
    $catalog = if (Test-Path -LiteralPath $catalogPath) { Read-ReleaseJson $catalogPath } else { [pscustomobject]@{schemaVersion=1; releases=@()} }
    $notes = [IO.File]::ReadAllText((Resolve-Path -LiteralPath $ChangesFile).Path)
    if ([string]::IsNullOrWhiteSpace($notes)) { throw 'Write release notes before publishing.' }
    $notesPath = Join-Path $repository ($policy.paths.releaseNotesPattern.Replace('<version>', $Version))
    $notesExist = Test-Path -LiteralPath $notesPath
    $notesChanged = $notesExist -and ([IO.File]::ReadAllText($notesPath) -cne $notes)
    if ($notesChanged -and -not $UpdateDraftNotes) { throw 'Release notes already exist with different contents. Use -UpdateDraftNotes to update an unpublished draft.' }
    $releaseDirectory = Join-Path $releaseRoot "v$Version"
    if (Test-Path -LiteralPath $releaseDirectory) { throw "Output already exists: $releaseDirectory. Choose a new version or inspect the previous attempt." }
    $dummyEntry = [pscustomobject]@{ id=$policy.platform.engineId; version=$Version; configuration='Release' }
    $null = Merge-ReleaseCatalog $catalog $dummyEntry
    $origin = ([uri]$policy.hosting.siteOrigin).AbsoluteUri.TrimEnd('/')
    $imports = @()
    if (-not $PrepareOnly -or $notesChanged) {
        Write-ReleaseStage 'Read public engine catalog'
        $public = Invoke-RestMethod -Uri "$origin/releases.json" -TimeoutSec 30
        if ($public.schemaVersion -ne 1 -or -not $public.releases) { throw 'Could not validate the public catalog.' }
        if (@($public.releases | Where-Object { $_.version -eq $Version }).Count) { throw 'This version is already public.' }
        # A stale local catalog must never make old public versions disappear.
        foreach ($old in $public.releases) {
            Assert-PublicRelease $old $policy.distribution.repository
            $matching = @($catalog.releases | Where-Object { $_.id -eq $old.id -and $_.version -eq $old.version -and $_.configuration -eq $old.configuration })
            if ($matching.Count -eq 0) {
                $imports += $old
            } elseif ($matching.Count -ne 1 -or $matching[0].sha256 -ne $old.sha256 -or $matching[0].bytes -ne $old.bytes) {
                throw "Local catalog conflicts with public version $($old.version)."
            }
        }
    }
    $sourceManifest = Join-Path $repository $policy.paths.sourceManifestCandidate
    $source = Read-ReleaseJson $sourceManifest
    if ($source.association -ne 'development' -or $source.configuration -ne 'Release' -or $source.toolset -ne 'v145') { throw 'A Release/v145 Development source manifest is required.' }
    $statePath = Join-Path $repository $policy.paths.publicationState
    $state = Read-ReleaseJson $statePath
    if (-not $PrepareOnly) {
        Write-ReleaseStage 'Read public Launcher catalog'
        $launchers = Invoke-RestMethod -Uri "$origin/launcher-releases.json" -TimeoutSec 30
        if ($launchers.schemaVersion -ne 1 -or -not $launchers.releases) { throw 'Could not validate the public Launcher catalog.' }
    }
    Write-ReleaseStage 'Check local build and publication tools'
    foreach ($command in @('node', 'npm.cmd')) { $null = Get-Command $command -ErrorAction Stop }
    if (-not (Test-Path -LiteralPath 'Project/Website/node_modules/.bin/wrangler.cmd')) { throw 'Run npm.cmd ci in Project/Website first.' }
    $locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (-not (Test-Path -LiteralPath $locator)) { throw 'Visual Studio C++ tools are required.' }
    # 配布物を作る前にアカウントを確定し、GitHubへの書き込み権限を確認する。
    if (-not $PrepareOnly) {
        Write-ReleaseStage 'Check GitHub release authentication'
        & node 'Project/Website/scripts/github-releases.mjs' --check
        if ($LASTEXITCODE -ne 0) { throw 'GitHub release authentication preflight failed.' }
    }
    if ($CheckOnly) { Write-Output "Preflight OK: $Version. $($imports.Count) public versions will be kept by reference (no build or publication performed)."; return }
    $work = Join-Path $repository ('Generated/ReleaseWork/' + $Version + '-' + [guid]::NewGuid().ToString('N'))
    [IO.Directory]::CreateDirectory($work) | Out-Null
    Start-Transcript -Path (Join-Path $work 'release.log') | Out-Null
    $transcriptStarted = $true
    function Invoke-ReleaseStep([string]$Label, [string]$Script, [string[]]$Arguments) {
        Write-ReleaseStage $Label
        & $shell -NoProfile -ExecutionPolicy Bypass -File $Script @Arguments
        if ($LASTEXITCODE -ne 0) { throw "$Label failed (exit $LASTEXITCODE). See $work/release.log" }
    }
    if (-not $PrepareOnly) {
        Write-ReleaseStage 'Import existing public download records'
        # 公開済みZIPのURLと整合性情報だけを引き継ぎ、再ダウンロードを避ける。
        $publishedMap = Read-ReleaseJson 'Project/Website/published-assets.json'
        foreach ($old in $public.releases) {
            $key = "engines/$($old.id)-$($old.version)-$($old.configuration).zip"
            $publishedMap | Add-Member -Force NoteProperty $key ([pscustomobject]@{url=$old.url;sha256=$old.sha256;bytes=$old.bytes})
        }
        foreach ($launcher in $launchers.releases) {
            if ($launcher.id -ne 'nexus-launcher' -or $launcher.sha256 -cnotmatch '^[a-f0-9]{64}$' -or $launcher.bytes -le 0) { throw 'Invalid published Launcher entry.' }
            $key = "launcher/$($launcher.sha256)/launcherSetup.exe"
            $publishedMap | Add-Member -Force NoteProperty $key ([pscustomobject]@{url=$launcher.url;sha256=$launcher.sha256;bytes=$launcher.bytes;version=$launcher.version;changes=$(if ($publishedMap.PSObject.Properties[$key] -and $publishedMap.$key.PSObject.Properties["changes"] -and $publishedMap.$key.changes) { $publishedMap.$key.changes } else { $launcher.changes })})
        }
        Write-ReleaseJson 'Project/Website/published-assets.json' $publishedMap
        foreach ($old in $imports) {
            $catalog = [pscustomobject](Merge-ReleaseCatalog $catalog $old)
        }
    }
    # Build only the CLI here. The SDK publisher builds the libraries and installed hosts.
    Invoke-ReleaseStep 'Build Release CLI' 'Project/Tests/Invoke-GraphicsBuild.ps1' @('-Project','Project/Build/NexusProjectTool.vcxproj','-Configuration','Release')
    if ($notesChanged) {
        Copy-Item -LiteralPath $notesPath -Destination (Join-Path $work 'release-notes.before.md')
    }
    if (-not $notesExist -or $notesChanged) {
        [IO.File]::WriteAllText($notesPath, $notes, [Text.UTF8Encoding]::new($false))
    }
    $engine = Join-Path $releaseDirectory 'Engine'
    Invoke-ReleaseStep 'Build and validate Installed SDK' $policy.paths.installedSdkPublisher @('-SourceManifest',$sourceManifest,'-Destination',$engine,'-EngineId',$policy.platform.engineId,'-Version',$Version)
    $manifest = Join-Path $engine 'NexusEngine.nxengine'
    Invoke-ReleaseStep 'Installed SDK integrity tests' 'Project/Tests/InstalledEngine.Tests.ps1' @('-EngineManifest',$manifest,'-Configuration','Release')
    Invoke-ReleaseStep 'Template build and launch tests' 'Project/Tests/ProjectWorkflow.Tests.ps1' @('-EngineManifest',$manifest,'-Configuration','Release')
    Invoke-ReleaseStep 'Level migration regression test' 'Project/Tests/ProjectMigration.Tests.ps1' @('-SourceManifest',$sourceManifest,'-TargetManifest',$manifest,'-Configuration','Release','-LedgerOnly')
    $packages = Join-Path $releaseDirectory 'Packages'
    Invoke-ReleaseStep 'Create ZIP and SHA-256 catalog' $policy.paths.zipPublisher @('-EngineDirectory',$engine,'-ChangesFile',$notesPath,'-OutputDirectory',$packages)
    Write-ReleaseStage 'Verify ZIP and update local catalog'
    $entry = (Read-ReleaseJson (Join-Path $packages 'releases.local.json')).releases[0]
    $zip = Join-Path $packages $entry.url
    if ($entry.version -ne $Version -or $entry.id -ne $policy.platform.engineId -or $entry.configuration -ne 'Release' -or $entry.sha256 -ne (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant() -or $entry.bytes -ne (Get-Item -LiteralPath $zip).Length) { throw 'Package verification failed.' }
    $entry.url = "v$Version/Packages/$([IO.Path]::GetFileName($zip))"
    $merged = Merge-ReleaseCatalog $catalog $entry
    # Replace the catalog atomically after all local checks. Retain a recovery copy.
    $tempCatalog = "$catalogPath.$([guid]::NewGuid().ToString('N')).tmp"
    Write-ReleaseJson $tempCatalog $merged
    if (Test-Path -LiteralPath $catalogPath) { [IO.File]::Replace($tempCatalog, $catalogPath, (Join-Path $work 'releases.before.json')) } else { [IO.File]::Move($tempCatalog, $catalogPath) }
    $verification = Join-Path $repository ($policy.paths.verificationNotesPattern.Replace('<version>', $Version))
    $relativeWork = $work.Substring($repository.TrimEnd([char]92,[char]47).Length + 1).Replace([char]92,[char]47)
    $report = "# SDK $Version verification`n`nInstalled SDK integrity, template build/launch and the Level migration regression test passed.`n`nSHA-256: $($entry.sha256)`nBytes: $($entry.bytes)`nLog: $relativeWork/release.log`n`nGPU interactive operations and change-specific manual checks are not covered by this pipeline.`n"
    [IO.File]::WriteAllText($verification, $report + "`nPublication pending.`n", [Text.UTF8Encoding]::new($false))
    if ($PrepareOnly) { Write-Output "Prepared and verified locally: $packages"; return }
    Invoke-ReleaseStep 'Publish GitHub assets, website and verify public downloads' $policy.paths.websitePublisher.Replace('.cmd','.ps1') @('-SiteOrigin',$origin,'-ReleaseRoot',$releaseRoot,'-PublishVersion',$Version)
    Write-ReleaseStage 'Verify live catalog and save release records'
    # Check that the site actually advertises the requested version, not only an old deployment.
    $live = Invoke-RestMethod -Uri "$origin/releases.json?verify=$([guid]::NewGuid().ToString('N'))" -TimeoutSec 30
    $liveEntry = @($live.releases | Where-Object { $_.id -eq $entry.id -and $_.version -eq $Version -and $_.configuration -eq 'Release' })
    if ($liveEntry.Count -ne 1 -or $liveEntry[0].sha256 -ne $entry.sha256 -or $liveEntry[0].bytes -ne $entry.bytes) { throw 'The live catalog does not match the new package.' }
    [IO.File]::WriteAllText($verification, $report + "`nPublication check for this SDK only (not a full catalog audit): $origin`n", [Text.UTF8Encoding]::new($false))
    $history = @()
    if ($state.PSObject.Properties['verified_versions']) { $history = @($state.verified_versions) }
    $state | Add-Member -Force NoteProperty verified_versions @(($history + @($Version)) | Select-Object -Unique)
    $state | Add-Member -Force NoteProperty verified_at (Get-Date -Format 'yyyy-MM-dd')
    $state | Add-Member -Force NoteProperty verification_log "$relativeWork/release.log"
    $state | Add-Member -Force NoteProperty verification_document ($policy.paths.verificationNotesPattern.Replace('<version>', $Version))
    $state | Add-Member -Force NoteProperty sdk_build_id (Read-ReleaseJson $manifest).buildId
    $state | Add-Member -Force NoteProperty release_url ($liveEntry[0].url -replace '/download/([^/]+)/.*$', '/tag/$1')
    $state | Add-Member -Force NoteProperty verified_download_count 1
    $state | Add-Member -Force NoteProperty latest_sdk_version $Version
    $state | Add-Member -Force NoteProperty public_sdk_versions @($live.releases).Count
    $state | Add-Member -Force NoteProperty all_public_downloads_verified $false
    $state | Add-Member -Force NoteProperty site_verified $true
    $state | Add-Member -Force NoteProperty downloads_published $true
    $state | Add-Member -Force NoteProperty launcher_reused $true
    # Do not carry verification claims or deployment IDs over from the previous release.
    $state | Add-Member -Force NoteProperty launcher_client_verified $false
    $state | Add-Member -Force NoteProperty public_verification_document_verified $false
    $state | Add-Member -Force NoteProperty deployment_version $null
    $liveSnapshot = Join-Path $work 'public-releases.json'
    Write-ReleaseJson $liveSnapshot $live
    $state | Add-Member -Force NoteProperty final_site_verification "$relativeWork/public-releases.json"
    $state | Add-Member -Force NoteProperty latest_sdk_publication ([pscustomobject]@{
        version=$Version; verified_at=$state.verified_at; verification_document=$state.verification_document
        public_sdk_versions=$state.public_sdk_versions; sdk_build_id=$state.sdk_build_id
        release_url=$state.release_url; package_bytes=$entry.bytes; package_sha256=$entry.sha256
        deployment_version=$state.deployment_version
    })
    Write-ReleaseJson $statePath $state
    Write-Host "`nPublished and verified: $Version — $origin" -ForegroundColor Green
} finally {
    if ($transcriptStarted) { Stop-Transcript | Out-Null }
    if ($lock) { $lock.Dispose() }
    Pop-Location
}
