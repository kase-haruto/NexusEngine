param(
    [Parameter(Mandatory=$true)][string]$HostExecutable,
    [Parameter(Mandatory=$true)][string]$MonoRoot,
    [Parameter(Mandatory=$true)][string]$Bootstrap,
    [Parameter(Mandatory=$true)][string]$FixtureV1,
    [Parameter(Mandatory=$true)][string]$FixtureV2
)
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$output = Join-Path $repository ('Generated/MonoDebuggerTests/'+[guid]::NewGuid().ToString('N'))
$soft = Join-Path $MonoRoot 'lib/mono/4.5/Mono.Debugger.Soft.dll'
& dotnet build (Join-Path $PSScriptRoot 'Fixtures/MonoDebugger/MonoDebugger.csproj') -c Debug -o $output "-p:NexusMonoDebuggerAssembly=$soft" "-p:BaseIntermediateOutputPath=$output/obj/" --nologo -v:q
if($LASTEXITCODE -ne 0) { throw 'Debugger client build failed.' }
# 空きportを選ぶ。テスト用Host以外のEditorへ接続しない。
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
$listener.Start()
$port = $listener.LocalEndpoint.Port
$listener.Stop()
$start = [Diagnostics.ProcessStartInfo]::new([IO.Path]::GetFullPath($HostExecutable))
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WorkingDirectory = $repository
$start.RedirectStandardOutput = $true
$start.RedirectStandardError = $true
foreach($argument in @($MonoRoot,$Bootstrap,$FixtureV1,$FixtureV2)) { $start.ArgumentList.Add([IO.Path]::GetFullPath($argument)) }
$start.EnvironmentVariables['NEXUS_MONO_DEBUG_PORT'] = "$port"
$start.EnvironmentVariables['NEXUS_MONO_DEBUG_WAIT'] = '1'
$child = [Diagnostics.Process]::Start($start)
$stdout = $child.StandardOutput.ReadToEndAsync()
$stderr = $child.StandardError.ReadToEndAsync()
try {
    $clientStart = [Diagnostics.ProcessStartInfo]::new((Join-Path $MonoRoot 'bin/mono.exe'))
    $clientStart.UseShellExecute = $false
    $clientStart.CreateNoWindow = $true
    $clientStart.RedirectStandardOutput = $true
    $clientStart.RedirectStandardError = $true
    $clientStart.ArgumentList.Add((Join-Path $output 'MonoDebugger.exe'))
    $clientStart.ArgumentList.Add("$port")
    $client = [Diagnostics.Process]::Start($clientStart)
    $clientOutput = $client.StandardOutput.ReadToEndAsync()
    $clientErrors = $client.StandardError.ReadToEndAsync()
    try {
        if(-not $client.WaitForExit(30000)) { throw 'Debugger client timed out.' }
        $clientText = $clientOutput.GetAwaiter().GetResult()+$clientErrors.GetAwaiter().GetResult()
        [IO.File]::WriteAllText((Join-Path $output 'debugger.log'),$clientText)
        Write-Output $clientText
        if($client.ExitCode -ne 0 -or $clientText -notmatch 'PASS: actual Script breakpoint stopped') { throw 'Real Script breakpoint test failed.' }
    } finally {
        if(-not $client.HasExited) { $client.Kill(); $client.WaitForExit() }
        $client.Dispose()
    }
    if(-not $child.WaitForExit(30000) -or $child.ExitCode -ne 0) { throw 'Mono gameplay regression failed after debugger detach.' }
    Write-Output 'PASS: debugger detach resumed gameplay, Domain reload and cleanup.'
} finally {
    if(-not $child.HasExited) { $child.Kill() }
    $child.WaitForExit()
    [IO.File]::WriteAllText((Join-Path $output 'host.log'),$stdout.GetAwaiter().GetResult()+$stderr.GetAwaiter().GetResult())
    $child.Dispose()
}
