param(
    [ValidateSet('Debug', 'Develop', 'Release')][string]$Configuration = 'Debug',
    [string]$Project = 'Project/NexusEngine.vcxproj',
    [string]$MSBuildPath,
    [string]$IsolatedOutput,
    [hashtable]$BuildProperties = @{}
)
$ErrorActionPreference = 'Stop'
$workspace = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
if (-not $MSBuildPath) {
    $locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $MSBuildPath = @(& $locator -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\amd64\MSBuild.exe')[0]
}
if (-not $MSBuildPath -or -not (Test-Path -LiteralPath $MSBuildPath)) { throw 'MSBuild was not found. Supply -MSBuildPath.' }
$projectPath = (Resolve-Path (Join-Path $workspace $Project)).Path
$start = [System.Diagnostics.ProcessStartInfo]::new()
$start.FileName = $MSBuildPath
$start.WorkingDirectory = $workspace
$start.UseShellExecute = $false
# Some tool hosts provide both Path and PATH; Framework MSBuild treats those names as
# the same key and fails before CL starts. Normalize the child environment only.
$buildEnvironment = @{}
foreach ($entry in $start.Environment.GetEnumerator()) { $buildEnvironment[$entry.Key] = $entry.Value }
$start.Environment.Clear()
foreach ($key in $buildEnvironment.Keys) { $start.Environment[$key] = $buildEnvironment[$key] }
$arguments = [System.Collections.Generic.List[string]]::new()
$arguments.Add($projectPath)
$arguments.Add("/p:Configuration=$Configuration")
$arguments.Add('/p:Platform=x64')
$arguments.Add("/p:SolutionDir=$workspace\Project\")
$arguments.Add('/m')
$arguments.Add('/verbosity:quiet')
foreach($key in $BuildProperties.Keys) {
    if($key -notmatch '^[A-Za-z][A-Za-z0-9_]*$') { throw 'Invalid MSBuild property name.' }
    $arguments.Add("/p:${key}=$($BuildProperties[$key])")
}
if($IsolatedOutput) {
    # 並行開発中の既存成果物と中間物には触れず、検証専用Directoryを使う。
    $isolatedRoot = [IO.Path]::GetFullPath((Join-Path $workspace $IsolatedOutput))
    $arguments.Add("/p:OutDir=$isolatedRoot\bin\")
    $arguments.Add("/p:IntDir=$isolatedRoot\obj\")
}
# Windows PowerShell 5.1 exposes only Arguments. Quote each token for the
# Windows argv parser, doubling backslashes before quotes and the closing quote.
$start.Arguments = ($arguments | ForEach-Object {
    '"' + ($_ -creplace '(\\*)"', '$1$1\"' -creplace '(\\+)$', '$1$1') + '"'
}) -join ' '
$process = [System.Diagnostics.Process]::Start($start)
$process.WaitForExit()
exit $process.ExitCode
