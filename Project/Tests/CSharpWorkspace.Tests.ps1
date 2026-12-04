param([string]$EngineManifest)
$ErrorActionPreference = 'Stop'
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
if(-not $EngineManifest) { $EngineManifest = Join-Path $repository 'NexusEngine.Debug.nxengine' }
$engine = Get-Content -LiteralPath $EngineManifest -Raw | ConvertFrom-Json
$root = Join-Path $repository ('Generated/CSharpWorkspaceTests/'+[guid]::NewGuid().ToString('N')+'/日本語 Game')
$utf8 = [Text.UTF8Encoding]::new($false)
function Put([string]$Name,[string]$Text) {
    $path = Join-Path $root $Name
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
    [IO.File]::WriteAllText($path,$Text,$utf8)
}
function Require([bool]$Condition,[string]$Message) { if(-not $Condition) { throw $Message } }
$project = @{schemaVersion=1;engine=@{association=$engine.association;id=$engine.id;version=$engine.version};paths=@{config='Config'};modules=@(@{id='Game';language='CSharp';path='Source/Game';type='Game';dependencies=@()})}
$targets = @{schemaVersion=1;managedRuntime='Mono';runtimeProject='GameRuntime.vcxproj';editorProject='GameEditor.vcxproj';runtimeExecutable='Build/Bin/x64/{configuration}/GameRuntime.exe';editorExecutable='Build/Bin/x64/{configuration}/GameEditor.exe';managedBootstrap='Build/Bin/x64/{configuration}/Managed/Nexus.Managed.Bootstrap.dll';gameScripts='Build/Bin/x64/{configuration}/Managed/GameScripts.dll'}
Put 'Game.nxproject' ($project | ConvertTo-Json -Depth 10)
Put 'Config/BuildTargets.json' ($targets | ConvertTo-Json)
Put 'Directory.Build.props' '<Project><PropertyGroup><KeepUserValue>kept</KeepUserValue></PropertyGroup></Project>'
Put '.vscode/settings.json' '// User JSONC stays byte-identical'
$template = [IO.File]::ReadAllText((Join-Path $repository 'Project/Templates/Samples/ManagedGameplay/GameScripts.csproj.in')).Replace('@SOURCE@','Source')
Put 'GameScripts.csproj' ($template.Replace('SDK/Managed/Nexus.Managed.dll','Build/Bin/x64/$(Configuration)/Managed/Nexus.Managed.dll').Replace('<ItemGroup>','<!-- user comment --><ItemGroup>'))
Put 'Source/Game/Probe.cs' @'
using Nexus.Managed;
public sealed class Probe : ScriptBehaviour
{
    [SerializeField, FormerlySerializedAs("_oldSpeed"), InspectorName("Speed")]
    [Header("Movement"), Space, Tooltip("Units per second"), Range(0, 20)]
    private float _speed = 5;

    [Expose("hits"), ReadOnlyInInspector] public int Hits { get; set; }
    [SerializeField, HideInInspector] private int _hidden = 1;

    protected override void OnUpdate(float dt)
    {
        InputActions actions = World.ReadActions();
        LocalTransform transform = Entity.Transform;
        Hits = _hidden + (int)(_speed * dt);
    }
}
'@
$configure = Join-Path $repository 'Project/Tools/Project/Configure-CSharpWorkspace.ps1'
& $configure -ProjectFile (Join-Path $root 'Game.nxproject') -EngineManifest $EngineManifest
$api = Join-Path $root 'SDK/Managed/Nexus.Managed.dll'
Require ([IO.File]::Exists($api) -and [IO.File]::Exists([IO.Path]::ChangeExtension($api,'.xml'))) 'SDK files are missing.'
Require (-not [IO.Directory]::Exists((Join-Path $root 'Build'))) 'SDK provisioning created runtime output.'
Require ([IO.File]::ReadAllText((Join-Path $root 'GameScripts.csproj')).Contains('<!-- user comment -->')) 'Project XML comment changed.'
$apiHash = (Get-FileHash -LiteralPath $api).Hash
[IO.File]::WriteAllText($api,'stale')
$workspacePath = Join-Path $root 'Nexus.CSharp.code-workspace'
$before = [IO.File]::ReadAllText($workspacePath)
$snippetPath = Join-Path $root '.vscode/Nexus.CSharp.code-snippets'
$snippetText = [IO.File]::ReadAllText($snippetPath)
$snippets = $snippetText | ConvertFrom-Json
Require ($snippets.'Nexus exposed property with a stable ID'.body[0] -ceq '[Expose("${1:speed}")]') 'The Expose ID snippet lost its quoted placeholder.'
Require ($snippets.'Nexus exposed property with a custom label'.body[0] -ceq '[Expose("${1:speed}", "${2:Movement speed}")]') 'The Expose label snippet lost its quoted placeholders.'
Require ($snippets.'Nexus serialized field'.body[0] -ceq '[SerializeField]') 'The serialized field snippet is missing.'
Require ($snippets.'Nexus exposed numeric slider'.body[0] -ceq '[Expose, Range(${1:0f}, ${2:10f})]') 'The numeric slider snippet is missing.'
& $configure -ProjectFile (Join-Path $root 'Game.nxproject') -EngineManifest $EngineManifest
Require ((Get-FileHash -LiteralPath $api).Hash -eq $apiHash) 'Stale SDK was not repaired.'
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
Require (($workspace.tasks.tasks | Where-Object label -eq 'Nexus: Start Runtime for C# Debug').dependsOn -ceq 'Nexus: Build Runtime') 'Runtime debug task does not build first.'
Put '.vscode/settings.json' '{"dotnet.defaultSolution":".vscode/NexusScripts.sln","omnisharp.defaultLaunchSolution":".vscode/NexusScripts.sln","omnisharp.enableRoslynAnalyzers":true,"editor.renderValidationDecorations":"on","dotnet.preferCSharpExtension":true,"dotnet.server.useOmnisharp":true,"omnisharp.useModernNet":false}'
& $configure -ProjectFile (Join-Path $root 'Game.nxproject') -EngineManifest $EngineManifest
$migrated = Get-Content -Raw -LiteralPath (Join-Path $root '.vscode/settings.json') | ConvertFrom-Json
Require ($migrated.'dotnet.server.useOmnisharp' -eq $false -and $migrated.'dotnet.defaultSolution' -ceq '.vscode/NexusScripts.sln') 'Generated OmniSharp settings were not migrated.'
# GameのBuild前に全構成から同じNexus APIを解決する。
foreach($configuration in @('Debug','Develop','Release')) {
    $references = & dotnet msbuild (Join-Path $root 'GameScripts.csproj') -restore -t:ResolveReferences "-p:Configuration=$configuration" -p:DesignTimeBuild=true -getItem:ReferencePath -nologo -v:q
    Require ($LASTEXITCODE -eq 0 -and ($references -join "`n").Replace('\\','/') -match 'SDK/Managed/Nexus.Managed.dll') "Design-time API resolution failed: $configuration"
    & dotnet build (Join-Path $root 'GameScripts.csproj') -c $configuration --nologo -v:q
    Require ($LASTEXITCODE -eq 0) "C# project cannot resolve the Engine API: $configuration"
}
$pdb = Join-Path $root 'bin/Debug/net48/GameScripts.pdb'
Require ([Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($pdb),0,4) -ceq 'BSJB') 'Portable PDB was not generated.'
Put 'Source/Game/Probe.cs' 'using Nexus.Managed; public sealed class Probe : ScriptBehaviour { protected override void OnUpdate(float dt) { var entity = Entity } }'
$diagnostics = & dotnet build (Join-Path $root 'GameScripts.csproj') -c Debug --nologo -v:q 2>&1
Require ($LASTEXITCODE -ne 0 -and ($diagnostics -join "`n") -match 'Probe.cs\(\d+,\d+\): error CS1002') 'Compiler did not emit source/line/column diagnostics.'
Write-Output 'PASS: workspace, preserved user settings, API resolution, portable symbols, and syntax diagnostics.'
