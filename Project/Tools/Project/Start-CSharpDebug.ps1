param(
    [Parameter(Mandatory=$true)][string]$ProjectFile,
    [string]$EngineManifest,
    [ValidateSet('Editor','Runtime')][string]$Kind = 'Editor',
    [ValidateSet('Debug','Develop','Release')][string]$Configuration = 'Debug',
    [ValidateRange(1,65535)][int]$DebugPort = 55555
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($ProjectFile))
$project = Get-Content -Raw -LiteralPath $ProjectFile | ConvertFrom-Json
$targets = Get-Content -Raw -LiteralPath (Join-Path $root ($project.paths.config+'/BuildTargets.json')) | ConvertFrom-Json
if($targets.managedRuntime -cne 'Mono') { throw 'This debug launcher requires a Mono Project.' }
$output = if($Kind -ceq 'Runtime') { $targets.runtimeExecutable } else { $targets.editorExecutable }
$relative = $output.Replace('{configuration}',$Configuration)
$executable = [IO.Path]::GetFullPath((Join-Path $root $relative))
if(-not $executable.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase) -or -not [IO.File]::Exists($executable)) { throw "Build the $Kind before starting C# debugging." }
# 子Editorだけに環境変数を渡す。常用Editorや他ProjectへDebugger設定を残さない。
$start = [Diagnostics.ProcessStartInfo]::new($executable)
$start.WorkingDirectory = $root
$start.UseShellExecute = $false
$arguments = @('--project', [IO.Path]::GetFullPath($ProjectFile))
if($EngineManifest) {
    $manifestPath = [IO.Path]::GetFullPath($EngineManifest)
    $manifest = Get-Content -Raw -LiteralPath $manifestPath | ConvertFrom-Json
    $engineData = [IO.Path]::GetFullPath((Join-Path ([IO.Path]::GetDirectoryName($manifestPath)) $manifest.paths.data))
    $arguments += @('--engine', $engineData)
    if($Kind -ceq 'Editor') {
        $arguments += @('--engine-manifest', $manifestPath)
    }
}
# Windows PowerShell 5.1ではArgumentListがない。パスはファイルまたは末尾区切りのない絶対ディレクトリ。
$start.Arguments = ($arguments | ForEach-Object { '"' + $_.TrimEnd('\','/') + '"' }) -join ' '
$start.EnvironmentVariables['NEXUS_MONO_DEBUG_PORT'] = "$DebugPort"
$start.EnvironmentVariables['NEXUS_MONO_DEBUG_WAIT'] = '1'
$child = [Diagnostics.Process]::Start($start)
Write-Output "Started $Kind PID $($child.Id). Mono debugger listens on 127.0.0.1:$DebugPort when gameplay starts."
