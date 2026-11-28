param(
    [Parameter(Mandatory=$true)][string]$ProjectFile,
    [ValidateSet('Debug','Develop')][string]$Configuration = 'Debug',
    [ValidateRange(1,65535)][int]$DebugPort = 55555
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($ProjectFile))
$project = Get-Content -Raw -LiteralPath $ProjectFile | ConvertFrom-Json
$targets = Get-Content -Raw -LiteralPath (Join-Path $root ($project.paths.config+'/BuildTargets.json')) | ConvertFrom-Json
if($targets.managedRuntime -cne 'Mono') { throw 'This debug launcher requires a Mono Project.' }
$relative = $targets.editorExecutable.Replace('{configuration}',$Configuration)
$executable = [IO.Path]::GetFullPath((Join-Path $root $relative))
if(-not $executable.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase) -or -not [IO.File]::Exists($executable)) { throw 'Build the Editor before starting C# debugging.' }
# 子Editorだけに環境変数を渡す。常用Editorや他ProjectへDebugger設定を残さない。
$start = [Diagnostics.ProcessStartInfo]::new($executable)
$start.WorkingDirectory = $root
$start.UseShellExecute = $false
$start.EnvironmentVariables['NEXUS_MONO_DEBUG_PORT'] = "$DebugPort"
$start.EnvironmentVariables['NEXUS_MONO_DEBUG_WAIT'] = '1'
$child = [Diagnostics.Process]::Start($start)
Write-Output "Started Editor PID $($child.Id). Press Play, then attach Nexus: Attach C# (Mono) in VS Code."
