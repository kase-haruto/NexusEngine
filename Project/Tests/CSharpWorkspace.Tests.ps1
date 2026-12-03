param([Parameter(Mandatory=$true)][string]$ApiAssembly)
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$root = Join-Path $repository ('Generated/CSharpWorkspaceTests/'+[guid]::NewGuid().ToString('N')+'/日本語 Game')
$utf8 = [Text.UTF8Encoding]::new($false)
function Put([string]$Name,[string]$Text) {
    $path = Join-Path $root $Name
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
    [IO.File]::WriteAllText($path,$Text,$utf8)
}
function Require([bool]$Condition,[string]$Message) { if(-not $Condition) { throw $Message } }
$project = @{schemaVersion=1;paths=@{config='Config'};modules=@(@{id='Game';language='CSharp';path='Source/Game';type='Game';dependencies=@()})}
$targets = @{schemaVersion=1;managedRuntime='Mono';runtimeProject='GameRuntime.vcxproj';editorProject='GameEditor.vcxproj';runtimeExecutable='Build/Bin/x64/{configuration}/GameRuntime.exe';editorExecutable='Build/Bin/x64/{configuration}/GameEditor.exe';managedBootstrap='Build/Bin/x64/{configuration}/Managed/Nexus.Managed.Bootstrap.dll';gameScripts='Build/Bin/x64/{configuration}/Managed/GameScripts.dll'}
Put 'Game.nxproject' ($project | ConvertTo-Json -Depth 10)
Put 'Config/BuildTargets.json' ($targets | ConvertTo-Json)
Put 'Directory.Build.props' '<Project><PropertyGroup><KeepUserValue>kept</KeepUserValue></PropertyGroup></Project>'
Put '.vscode/settings.json' '// User JSONC stays byte-identical'
$template = [IO.File]::ReadAllText((Join-Path $repository 'Project/Templates/Samples/ManagedGameplay/GameScripts.csproj.in')).Replace('@SOURCE@','Source')
Put 'GameScripts.csproj' $template
Put 'Source/Game/Probe.cs' @'
using Nexus.Managed;
public sealed class Probe : ScriptBehaviour
{
    [SerializeField, FormerlySerializedAs("_oldSpeed"), InspectorName("Speed")]
    [Header("Movement"), Space, Tooltip("Units per second"), Range(0, 20)]
    private float _speed = 5;

    [Expose("hits"), ReadOnlyInInspector] public int Hits { get; set; }
    [SerializeField, HideInInspector] private int _hidden = 1;

    protected override void OnUpdate(float dt) { Hits = _hidden + (int)(_speed * dt); }
}
'@
$api = Join-Path $root 'Build/Bin/x64/Debug/Managed/Nexus.Managed.dll'
[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($api)) | Out-Null
Copy-Item -LiteralPath $ApiAssembly -Destination $api
$configure = Join-Path $repository 'Project/Tools/Project/Configure-CSharpWorkspace.ps1'
& $configure -ProjectFile (Join-Path $root 'Game.nxproject') -EngineManifest (Join-Path $repository 'NexusEngine.Debug.nxengine')
$workspacePath = Join-Path $root 'Nexus.CSharp.code-workspace'
$before = [IO.File]::ReadAllText($workspacePath)
$snippetPath = Join-Path $root '.vscode/Nexus.CSharp.code-snippets'
$snippetText = [IO.File]::ReadAllText($snippetPath)
$snippets = $snippetText | ConvertFrom-Json
Require ($snippets.'Nexus exposed property with a stable ID'.body[0] -ceq '[Expose("${1:speed}")]') 'The Expose ID snippet lost its quoted placeholder.'
Require ($snippets.'Nexus exposed property with a custom label'.body[0] -ceq '[Expose("${1:speed}", "${2:Movement speed}")]') 'The Expose label snippet lost its quoted placeholders.'
Require ($snippets.'Nexus serialized field'.body[0] -ceq '[SerializeField]') 'The serialized field snippet is missing.'
Require ($snippets.'Nexus exposed numeric slider'.body[0] -ceq '[Expose, Range(${1:0f}, ${2:10f})]') 'The numeric slider snippet is missing.'
& $configure -ProjectFile (Join-Path $root 'Game.nxproject') -EngineManifest (Join-Path $repository 'NexusEngine.Debug.nxengine')
Require ($before -ceq [IO.File]::ReadAllText($workspacePath)) 'Workspace generation is not idempotent.'
Require ($snippetText -ceq [IO.File]::ReadAllText($snippetPath)) 'Snippet generation is not idempotent.'
Require ([IO.File]::ReadAllText((Join-Path $root '.vscode/settings.json')) -ceq '// User JSONC stays byte-identical') 'User VS Code settings changed.'
[xml]$props = Get-Content -Raw -LiteralPath (Join-Path $root 'Directory.Build.props')
Require ($props.Project.PropertyGroup.KeepUserValue -ceq 'kept') 'User MSBuild settings changed.'
$solution = Join-Path $root '.vscode/NexusScripts.sln'
& dotnet sln $solution list
Require ($LASTEXITCODE -eq 0) 'Generated solution is invalid.'
$workspace = $before | ConvertFrom-Json
Require ($workspace.launch.configurations[0].type -ceq 'mono') 'Mono debugger selection is missing.'
Require ($workspace.tasks.tasks[0].problemMatcher[0] -ceq '$msCompile') 'Compiler problems matcher is missing.'
# DesignTimeBuildで実APIを解決できることと、普通のコンパイルでNexus型を参照できることを確認する。
& dotnet build (Join-Path $root 'GameScripts.csproj') -c Debug --nologo -v:q
Require ($LASTEXITCODE -eq 0) 'C# project cannot resolve the Engine API.'
$pdb = Join-Path $root 'bin/Debug/net48/GameScripts.pdb'
Require ([Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($pdb),0,4) -ceq 'BSJB') 'Portable PDB was not generated.'
$references = & dotnet msbuild (Join-Path $root 'GameScripts.csproj') -t:ResolveReferences -p:DesignTimeBuild=true -getItem:ReferencePath -nologo
Require ($LASTEXITCODE -eq 0 -and ($references -join "`n") -match 'Nexus.Managed.dll') 'Design-time Engine API resolution failed.'
Put 'Source/Game/Probe.cs' 'using Nexus.Managed; public sealed class Probe : ScriptBehaviour { protected override void OnUpdate(float dt) { var entity = Entity } }'
$diagnostics = & dotnet build (Join-Path $root 'GameScripts.csproj') -c Debug --nologo -v:q 2>&1
Require ($LASTEXITCODE -ne 0 -and ($diagnostics -join "`n") -match 'Probe.cs\(\d+,\d+\): error CS1002') 'Compiler did not emit source/line/column diagnostics.'
$releaseApi = Join-Path $root 'Build/Bin/x64/Release/Managed/Nexus.Managed.dll'
[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($releaseApi)) | Out-Null
Copy-Item -LiteralPath $ApiAssembly -Destination $releaseApi
& $configure -ProjectFile (Join-Path $root 'Game.nxproject') -EngineManifest (Join-Path $repository 'NexusEngine.Debug.nxengine') -Configuration Release
$release = Get-Content -LiteralPath $workspacePath -Raw | ConvertFrom-Json
Require ($release.settings.'[csharp]'.'editor.quickSuggestions'.other -ceq 'on') 'Typed C# suggestions are disabled.'
Require ($release.settings.'dotnet.server.useOmnisharp' -eq $false -and $release.settings.'dotnet.preferCSharpExtension') 'Mono SDK-style projects must select the standalone Roslyn server.'
Require ($release.launch.configurations[0].address -ceq '127.0.0.1' -and ($release.tasks.tasks.label -contains 'Nexus: Start Runtime for C# Debug')) 'Release Mono debugging must use a separate loopback-only launch.'
$references = & dotnet msbuild (Join-Path $root 'GameScripts.csproj') -p:DesignTimeBuild=true -getProperty:NexusManagedApiPath -nologo
Require ($LASTEXITCODE -eq 0 -and ($references -join "`n") -ceq $releaseApi) 'Release workspace did not resolve its own API.'
Write-Output 'PASS: workspace, preserved user settings, API resolution, portable symbols, and syntax diagnostics.'
