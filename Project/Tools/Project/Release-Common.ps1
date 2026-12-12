# Shared validation for the interactive entry point and the release pipeline.
function Write-ReleaseStage([string]$Label) {
    Write-Host "=== $Label ==="
}
function Assert-ReleaseVersion([string]$Value) {
    if ($Value -cnotmatch '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$') {
        throw 'Version must be a stable SemVer such as 1.5.5.'
    }
}
function Read-ReleaseJson([string]$Path) {
    return Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
}
function Write-ReleaseJson([string]$Path, $Value) {
    [IO.File]::WriteAllText($Path, ($Value | ConvertTo-Json -Depth 30), [Text.UTF8Encoding]::new($false))
}
function Merge-ReleaseCatalog($Catalog, $Entry) {
    if ($Catalog.schemaVersion -ne 1 -or $null -eq $Catalog.releases) { throw 'Invalid local catalog.' }
    if (@($Catalog.releases | Where-Object { $_.id -eq $Entry.id -and $_.version -eq $Entry.version -and $_.configuration -eq $Entry.configuration }).Count) {
        throw "Version already exists: $($Entry.version). Existing releases will not be replaced."
    }
    return [ordered]@{ schemaVersion = 1; releases = @(@($Catalog.releases) + @($Entry) | Sort-Object { [version]$_.version } -Descending) }
}
function Get-NextReleaseVersion($Catalog) {
    $latest = @($Catalog.releases | Where-Object { $_.version -match '^\d+\.\d+\.\d+$' } | Sort-Object { [version]$_.version } -Descending | Select-Object -First 1)
    if (-not $latest.Count) { return '1.0.0' }
    $value = [version]$latest[0].version
    return "$($value.Major).$($value.Minor).$($value.Build + 1)"
}
function Assert-PublicRelease($Entry, [string]$Repository) {
    Assert-ReleaseVersion $Entry.version
    $url = [uri]$Entry.url
    $prefix = '/' + $Repository + '/releases/download/'
    if ($Entry.id -ne 'nexus' -or $Entry.configuration -ne 'Release' -or $Entry.sha256 -cnotmatch '^[a-f0-9]{64}$' -or $Entry.bytes -le 0 -or $url.Scheme -ne 'https' -or $url.Host -ne 'github.com' -or $url.UserInfo -or $url.Query -or $url.Fragment -or -not $url.AbsolutePath.StartsWith($prefix, [StringComparison]::Ordinal) -or $url.Segments.Count -ne 7 -or $url.Segments[-1] -cne "nexus-$($Entry.version)-Release.zip") {
        throw 'Invalid public release identity or download URL.'
    }
}
