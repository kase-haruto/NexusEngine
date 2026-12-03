param(
    [Parameter(Mandatory=$true)][string]$ProjectFile,
    [Parameter(Mandatory=$true)][string]$EngineManifest,
    [ValidateSet('Debug','Develop','Release')][string]$Configuration = 'Debug',
    [ValidateRange(1,65535)][int]$DebugPort = 55555,
    [switch]$PrepareApi
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($ProjectFile))
$project = Get-Content -Raw -LiteralPath $ProjectFile | ConvertFrom-Json
$enginePath = [IO.Path]::GetFullPath($EngineManifest)
$targets = Get-Content -Raw -LiteralPath (Join-Path $root ($project.paths.config+'/BuildTargets.json')) | ConvertFrom-Json
. (Join-Path $PSScriptRoot 'Managed-Runtime.ps1')
. (Join-Path $PSScriptRoot 'Project-ModuleOrder.ps1')
$runtime = Get-NexusManagedRuntime $targets
$plans = @(Get-NexusModuleBuildPlan $project $targets $root $Configuration)
$managed = @($plans | Where-Object { $_.language -ceq 'CSharp' -and $_.project -and $_.output })
if(-not $managed.Count) { throw 'This Project has no C# modules.' }
$utf8 = [Text.UTF8Encoding]::new($false)
function Write-Changed([string]$Path,[string]$Value) {
    if([IO.File]::Exists($Path) -and [IO.File]::ReadAllText($Path) -ceq $Value) { return }
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Path)) | Out-Null
    [IO.File]::WriteAllText($Path,$Value,$utf8)
}
function Xml([string]$Value) { return [Security.SecurityElement]::Escape($Value) }
# 言語serverがC++混在slnxの対応状況に依存しない、C#専用の従来形式Solutionを生成する。
# .vscode内に置き、既存のGame.slnx選択やユーザーのlaunch/settings.jsonを変更しない。
$solution = "Microsoft Visual Studio Solution File, Format Version 12.00`r`n# Visual Studio Version 17`r`n"
$ids = @()
foreach($item in $managed) {
    $relative = $item.project.Substring($root.Length+1).Replace('/','\')
    $sha = [Security.Cryptography.SHA256]::Create()
    try { $hash = $sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($relative)) } finally { $sha.Dispose() }
    $id = ([guid]::new([byte[]]$hash[0..15])).ToString().ToUpperInvariant()
    $ids += $id
    $solution += 'Project("{FAE04EC0-301F-11D3-BF4B-00C04F79EFBC}") = "'+[IO.Path]::GetFileNameWithoutExtension($relative)+'", "..\'+$relative+'", "{'+$id+'}"'+"`r`nEndProject`r`n"
}
$solution += "Global`r`n`tGlobalSection(SolutionConfigurationPlatforms) = preSolution`r`n`t`t${Configuration}|Any CPU = ${Configuration}|Any CPU`r`n`tEndGlobalSection`r`n`tGlobalSection(ProjectConfigurationPlatforms) = postSolution`r`n"
foreach($id in $ids) {
    $solution += "`t`t{$id}.${Configuration}|Any CPU.ActiveCfg = ${Configuration}|Any CPU`r`n`t`t{$id}.${Configuration}|Any CPU.Build.0 = ${Configuration}|Any CPU`r`n"
}
$solution += "`tEndGlobalSection`r`nEndGlobal`r`n"
Write-Changed (Join-Path $root '.vscode/NexusScripts.sln') $solution
$snippets = @'
{
  "Nexus auto-property": {
    "scope": "csharp",
    "prefix": "nxprop",
    "body": "public ${1:int} ${2:Value} { get; set; }$0"
  },
  "Nexus initialized auto-property": {
    "scope": "csharp",
    "prefix": "nxpropi",
    "body": "public ${1:float} ${2:Speed} { get; set; } = ${3:1f};$0"
  },
  "Nexus exposed property": {
    "scope": "csharp",
    "prefix": "nxexpose",
    "body": ["[Expose]", "public ${1:float} ${2:Speed} { get; set; } = ${3:1f};$0"]
  },
  "Nexus exposed property with a stable ID": {
    "scope": "csharp",
    "prefix": "nxexposeid",
    "body": ["[Expose(\"${1:speed}\")]", "public ${2:float} ${3:Speed} { get; set; } = ${4:1f};$0"]
  },
  "Nexus exposed property with a custom label": {
    "scope": "csharp",
    "prefix": "nxexposelabel",
    "body": ["[Expose(\"${1:speed}\", \"${2:Movement speed}\")]", "public ${3:float} ${4:Speed} { get; set; } = ${5:1f};$0"]
  },
  "Nexus ScriptBehaviour OnUpdate": {
    "scope": "csharp",
    "prefix": "nxupdate",
    "body": ["protected override void OnUpdate(float ${1:deltaTime})", "{", "\t$0", "}"]
  },
  "Nexus serialized field": {
    "scope": "csharp",
    "prefix": "nxserialize",
    "body": ["[SerializeField]", "private ${1:float} ${2:_speed} = ${3:1f};$0"]
  },
  "Nexus exposed numeric slider": {
    "scope": "csharp",
    "prefix": "nxrange",
    "body": ["[Expose, Range(${1:0f}, ${2:10f})]", "public ${3:float} ${4:Speed} { get; set; } = ${5:1f};$0"]
  }
}
'@
Write-Changed (Join-Path $root '.vscode/Nexus.CSharp.code-snippets') $snippets
$api = Join-Path ([IO.Path]::GetDirectoryName($managed[0].output)) 'Nexus.Managed.dll'
if(-not [IO.File]::Exists($api) -and $PrepareApi) {
    # 初回のC++ホストBuildを待たず、選択SDKとRuntimeのAPIだけをIDE用の出力に作る。
    $engine = Get-Content -Raw -LiteralPath $enginePath | ConvertFrom-Json
    $sdk = Join-Path ([IO.Path]::GetDirectoryName($enginePath)) $engine.paths.sdk
    $apiProject = Join-Path $sdk 'Managed/Nexus.Managed/Nexus.Managed.csproj'
    if(-not [IO.File]::Exists($apiProject)) { throw 'This SDK does not contain the Managed API project.' }
    $tfm = if($runtime -ceq 'Mono') { 'net48' } else { 'net10.0' }
    $ideOutput = Join-Path $root "Intermediate/IDE/$runtime/$Configuration"
    $escapedIntermediate = $ideOutput.Replace('%','%25').Replace('$','%24').Replace(';','%3B')
    & dotnet build $apiProject -c $Configuration -o $ideOutput "-p:NexusManagedRuntime=$runtime" "-p:TargetFramework=$tfm" "-p:NexusManagedIntermediateRoot=$escapedIntermediate/obj/" --nologo -v:q
    if($LASTEXITCODE -ne 0) { throw 'Could not build the Managed API for the IDE.' }
    $api = Join-Path $ideOutput 'Nexus.Managed.dll'
}
if(-not [IO.File]::Exists($api)) { throw "Build the Project host first; C# API reference is missing: $api" }
# DesignTimeBuild専用の参照解決。実Build/Reloadの明示APIパスは上書きしない。
$escapedApi = Xml $api.Replace('%','%25').Replace('$','%24').Replace(';','%3B')
$props = '<Project><PropertyGroup Condition="&apos;$(MSBuildProjectExtension)&apos;==&apos;.csproj&apos;"><DebugType>portable</DebugType><DebugSymbols>true</DebugSymbols><Optimize Condition="&apos;$(Configuration)&apos;!=&apos;Release&apos;">false</Optimize><AssemblySearchPath_UseCandidateAssemblyFiles>false</AssemblySearchPath_UseCandidateAssemblyFiles><BaseIntermediateOutputPath Condition="&apos;$(NexusManagedIntermediateRoot)&apos;==&apos;&apos;">$(MSBuildThisFileDirectory)Intermediate/Managed/$(MSBuildProjectName)/</BaseIntermediateOutputPath></PropertyGroup><PropertyGroup Condition="&apos;$(DesignTimeBuild)&apos;==&apos;true&apos;"><NexusManagedApiPath>'+$escapedApi+'</NexusManagedApiPath></PropertyGroup></Project>'
Write-Changed (Join-Path $root 'Nexus.CSharp.props') $props
$propsPath = Join-Path $root 'Directory.Build.props'
[xml]$directoryProps = if([IO.File]::Exists($propsPath)) { [IO.File]::ReadAllText($propsPath) } else { '<Project />' }
if(-not $directoryProps.SelectSingleNode('//*[local-name()="Import" and @Project="Nexus.CSharp.props"]')) {
    $import = $directoryProps.CreateElement('Import',$directoryProps.DocumentElement.NamespaceURI)
    $import.SetAttribute('Project','Nexus.CSharp.props')
    [void]$directoryProps.DocumentElement.AppendChild($import)
    Write-Changed $propsPath $directoryProps.OuterXml
}
$settings = [ordered]@{
    'dotnet.defaultSolution' = '.vscode/NexusScripts.sln'
    'dotnet.server.useOmnisharp' = $false
    'editor.renderValidationDecorations' = 'on'
    '[csharp]' = @{ 'editor.quickSuggestions' = @{ other = 'on' }; 'editor.suggestOnTriggerCharacters' = $true }
}
$extensions = @('ms-dotnettools.csharp')
$configurations = @()
if($runtime -ceq 'Mono') {
    # SDK形式のnet48もRoslynで解析する。旧OmniSharpと新しいMSBuildの組み合わせではproject loadが失敗する。
    $settings['dotnet.preferCSharpExtension'] = $true
    $extensions += 'ms-vscode.mono-debug'
    $configurations += @{ name='Nexus: Attach C# (Mono)'; type='mono'; request='attach'; address='127.0.0.1'; port=$DebugPort }
} else {
    # CoreCLRはネイティブホスト内にロードされるため、実行中のホストを選択する。
    $configurations += @{ name='Nexus: Attach C# (CoreCLR)'; type='coreclr'; request='attach'; processId='${command:pickProcess}' }
}
$buildScript = Join-Path $PSScriptRoot 'Build-Game.ps1'
$debugScript = Join-Path $PSScriptRoot 'Start-CSharpDebug.ps1'
$commonArgs = @('-NoProfile','-ExecutionPolicy','Bypass','-File')
$tasks = @(@{label='Nexus: Build Editor';type='process';command='powershell.exe';args=@($commonArgs+$buildScript+@('-ProjectFile',[IO.Path]::GetFullPath($ProjectFile),'-EngineManifest',$enginePath,'-Configuration',$Configuration));problemMatcher=@('$msCompile');group='build'})
if($runtime -ceq 'Mono') {
    $debugArgs = $commonArgs+$debugScript+@('-ProjectFile',[IO.Path]::GetFullPath($ProjectFile),'-EngineManifest',$enginePath,'-Configuration',$Configuration,'-DebugPort',"$DebugPort")
    $tasks += @{label='Nexus: Start Editor for C# Debug';type='process';command='powershell.exe';args=@($debugArgs);problemMatcher=@()}
    $tasks += @{label='Nexus: Start Runtime for C# Debug';type='process';command='powershell.exe';args=@($debugArgs+@('-Kind','Runtime'));problemMatcher=@()}
}
$workspace = [ordered]@{folders=@(@{path='.'});settings=$settings;extensions=@{recommendations=$extensions};launch=@{version='0.2.0';configurations=$configurations};tasks=@{version='2.0.0';tasks=$tasks}}
$workspacePath = Join-Path $root 'Nexus.CSharp.code-workspace'
Write-Changed $workspacePath ($workspace | ConvertTo-Json -Depth 20)
Write-Output "C# workspace: $workspacePath"
