# Resolve only SDKs that pass the same layout validation as the actual deployment.
# Explicit input is a contract, not a hint: never silently substitute another SDK.
function Resolve-PublishMonoRoot {
    param(
        [string]$DeploymentScript,
        [bool]$Explicit,
        [string]$ExplicitRoot,
        [System.Collections.IDictionary]$Candidates
    )
    $requiredMessage = 'Publishing requires the official Mono x64 SDK. Set -MonoRoot or NEXUS_MONO_ROOT; the runtime will be bundled for launcher users.'
    if($Explicit) {
        if(-not [IO.Directory]::Exists($ExplicitRoot)) {
            throw $requiredMessage
        }
        & $DeploymentScript -MonoRoot $ExplicitRoot -ValidateOnly
        return [pscustomobject]@{ Root=$ExplicitRoot; Source='-MonoRoot' }
    }
    $failures = @()
    foreach($entry in $Candidates.GetEnumerator()) {
        if([string]::IsNullOrWhiteSpace($entry.Value)) {
            continue
        }
        try {
            if(-not [IO.Directory]::Exists($entry.Value)) {
                throw 'directory does not exist'
            }
            & $DeploymentScript -MonoRoot $entry.Value -ValidateOnly
            return [pscustomobject]@{ Root=$entry.Value; Source=$entry.Key }
        } catch {
            $reason = "$($entry.Key): $($_.Exception.Message)"
            $failures += $reason
            Write-Verbose "Ignoring invalid Mono SDK candidate: $reason"
        }
    }
    throw "$requiredMessage Candidates: $($failures -join '; ')"
}
