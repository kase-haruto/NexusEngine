$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
. (Join-Path $repository 'Project/Tools/Project/Release-Common.ps1')
$checks = 0
function Assert($Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
    $script:checks++
}
foreach ($invalid in @('', '../1.0.0', '01.2.3', '1.2', '1.2.3;exit', '1.2.3-preview')) {
    $rejected = $false
    try { Assert-ReleaseVersion $invalid } catch { $rejected = $true }
    Assert $rejected "Accepted invalid version: $invalid"
}
$old = [pscustomobject]@{id='nexus';version='1.5.9';configuration='Release';url='old.zip';sha256='old';bytes=7}
$catalog = [pscustomobject]@{schemaVersion=1;releases=@($old)}
Assert ((Get-NextReleaseVersion $catalog) -eq '1.5.10') 'Patch version suggestion is wrong.'
$new = [pscustomobject]@{id='nexus';version='1.5.10';configuration='Release'}
$merged = Merge-ReleaseCatalog $catalog $new
Assert ($merged.releases[0].version -eq '1.5.10' -and $merged.releases[1].sha256 -eq 'old') 'Catalog sorting or old asset preservation failed.'
$rejected = $false
try { $null = Merge-ReleaseCatalog $catalog $old } catch { $rejected = $true }
Assert $rejected 'Duplicate version accepted.'
$publicEntry = [pscustomobject]@{id='nexus';version='1.5.6';configuration='Release';sha256=('a' * 64);bytes=123;url='https://github.com/kase-haruto/NexusEngine/releases/download/distribution-test/nexus-1.5.6-Release.zip'}
Assert-PublicRelease $publicEntry 'kase-haruto/NexusEngine'
$checks++
$publicEntry.url = 'https://example.com/other.zip'
$rejected = $false
try { Assert-PublicRelease $publicEntry 'kase-haruto/NexusEngine' } catch { $rejected = $true }
Assert $rejected 'A foreign historical download source was accepted.'

# Execute the real orchestrator in a sandbox with child scripts replaced by fixtures.
# No C++ build, account authentication, GitHub upload, or deployment occurs here.
$sandbox = Join-Path $repository ('Generated/OneClickReleaseTests/' + [guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($sandbox) | Out-Null
function Put([string]$Relative, [string]$Text) {
    $path = Join-Path $sandbox $Relative
    [IO.Directory]::CreateDirectory((Split-Path $path)) | Out-Null
    [IO.File]::WriteAllText($path, $Text, [Text.UTF8Encoding]::new($true))
}
foreach ($file in @('Release-Common.ps1','Publish-EngineRelease.ps1')) {
    Put "Project/Tools/Project/$file" ([IO.File]::ReadAllText((Join-Path $repository "Project/Tools/Project/$file")))
}
Copy-Item -LiteralPath (Join-Path $repository 'release-policy.json') -Destination $sandbox
Put 'Generated/EngineReleases/releases.local.json' ($catalog | ConvertTo-Json -Depth 8)
Put 'NexusEngine.PackageSource.nxengine' '{"association":"development","configuration":"Release","toolset":"v145"}'
Put 'notes.md' '# Test release'
Put 'Project/Website/node_modules/.bin/wrangler.cmd' '@exit /b 99'
Put 'Project/Docs/.keep' ''
Put 'Generated/Launcher/Setup/launcherSetup.exe' 'test installer bytes'
Put 'Generated/Launcher/Launcher/launcher.json' '{"catalogUrl":"https://nexus-engine.nexus-engine-website.workers.dev/releases.json"}'
Put 'Project/Website/deployment-status.json' '{"installer":"Generated/Launcher/Setup/launcherSetup.exe"}'
$installer = Join-Path $sandbox 'Generated/Launcher/Setup/launcherSetup.exe'
$hash = (Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash.ToLowerInvariant()
Put 'Project/Website/published-assets.json' (@{ "launcher/$hash/launcherSetup.exe" = @{bytes=(Get-Item $installer).Length} } | ConvertTo-Json -Depth 8)
$step = @'
param([string]$Project,[string]$Configuration,[string]$EngineManifest)
Add-Content -LiteralPath steps.txt -Value $MyInvocation.MyCommand.Name
if (Test-Path fail-step.txt) { exit 17 }
'@
Put 'Project/Tests/Invoke-GraphicsBuild.ps1' $step
Put 'Project/Tests/InstalledEngine.Tests.ps1' $step
Put 'Project/Tests/ProjectWorkflow.Tests.ps1' $step
Put 'Project/Tests/ProjectMigration.Tests.ps1' @'
param($SourceManifest,$TargetManifest,$Configuration,[switch]$LedgerOnly)
if (-not $LedgerOnly -or -not (Test-Path -LiteralPath $TargetManifest)) { exit 18 }
Add-Content -LiteralPath steps.txt -Value $MyInvocation.MyCommand.Name
'@
Put 'Project/Tools/Engine/Publish-Engine.ps1' @'
param($SourceManifest,$Destination,$EngineId,$Version)
New-Item -ItemType Directory -Path $Destination | Out-Null
@{id=$EngineId;version=$Version;configuration='Release';association='installed';buildId='fixture'} | ConvertTo-Json | Set-Content (Join-Path $Destination 'NexusEngine.nxengine')
'@
Put 'Project/Tools/Project/New-EngineRelease.ps1' @'
param($EngineDirectory,$ChangesFile,$OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory | Out-Null
$manifest = Get-Content (Join-Path $EngineDirectory 'NexusEngine.nxengine') -Raw | ConvertFrom-Json
$zip = Join-Path $OutputDirectory "nexus-$($manifest.version)-Release.zip"
[IO.File]::WriteAllText($zip, 'fake package')
@{schemaVersion=1;releases=@(@{id='nexus';version=$manifest.version;configuration='Release';url=[IO.Path]::GetFileName($zip);sha256=(Get-FileHash $zip).Hash.ToLowerInvariant();bytes=(Get-Item $zip).Length})} | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $OutputDirectory 'releases.local.json')
'@
Put 'Project/Website/scripts/Publish-Website.ps1' "throw 'Publication must not occur in this test.'"
$shell = (Get-Process -Id $PID).Path
$runner = Join-Path $sandbox 'Project/Tools/Project/Publish-EngineRelease.ps1'
$prepareOutput = & $shell -NoProfile -File $runner -Version 1.5.10 -ChangesFile (Join-Path $sandbox 'notes.md') -PrepareOnly
Assert ($LASTEXITCODE -eq 0) 'Prepare-only orchestration failed.'
Assert ($prepareOutput -contains '=== Verify ZIP and update local catalog ===') 'The final preparation stage was not reported.'
$result = Read-ReleaseJson (Join-Path $sandbox 'Generated/EngineReleases/releases.local.json')
Assert ($result.releases.Count -eq 2 -and $result.releases[0].url -eq 'v1.5.10/Packages/nexus-1.5.10-Release.zip') 'Merged catalog is incorrect.'
Assert ($result.releases[1].sha256 -eq 'old') 'Old entry changed.'
Assert ((Get-Content (Join-Path $sandbox 'steps.txt')).Count -eq 4) 'Required build/tests did not run.'
$before = [IO.File]::ReadAllText((Join-Path $sandbox 'Generated/EngineReleases/releases.local.json'))
Put 'fail-step.txt' 'fail'
$failureOutput = & {
    # Windows PowerShell 5.1 can treat redirected native stderr as a terminating error.
    $ErrorActionPreference = 'Continue'
    & $shell -NoProfile -File $runner -Version 1.5.11 -ChangesFile (Join-Path $sandbox 'notes.md') -PrepareOnly 2>&1 | Out-String
}
Assert ($LASTEXITCODE -ne 0) 'Failed child step was ignored.'
Assert ($failureOutput -match '=== Build Release CLI ===' -and $failureOutput -match 'failed \(exit 17\)') 'The failed stage and child exit code were not reported.'
Assert (-not (Test-Path (Join-Path $sandbox 'Generated/EngineReleases/v1.5.11'))) 'SDK created after failed CLI build.'
Assert ([IO.File]::ReadAllText((Join-Path $sandbox 'Generated/EngineReleases/releases.local.json')) -eq $before) 'Catalog changed after failed build.'
# Holding the same lock must reject a second invocation before any build.
$handle = [IO.File]::Open((Join-Path $sandbox 'Generated/EngineReleases/.release.lock'), 'Open', 'ReadWrite', 'None')
try {
    & {
        # Windows PowerShell 5.1 can treat redirected native stderr as a terminating error.
        $ErrorActionPreference = 'Continue'
        & $shell -NoProfile -File $runner -Version 1.5.12 -ChangesFile (Join-Path $sandbox 'notes.md') -PrepareOnly 2>&1 | Out-String | Write-Host
    }
    Assert ($LASTEXITCODE -ne 0) 'Concurrent release lock was ignored.'
} finally { $handle.Dispose() }
Write-Host "Passed $checks checks. Fixtures: $sandbox"
