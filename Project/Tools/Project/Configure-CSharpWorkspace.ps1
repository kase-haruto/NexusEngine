param(
    [Parameter(Mandatory=$true)][string]$ProjectFile,
    [Parameter(Mandatory=$true)][string]$EngineManifest,
    [ValidateSet('Debug','Develop','Release')][string]$Configuration = 'Debug',
    [ValidateRange(1,65535)][int]$DebugPort = 55555
)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$root = [IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($ProjectFile))
$project = Get-Content -Raw -Encoding UTF8 -LiteralPath $ProjectFile | ConvertFrom-Json
$enginePath = [IO.Path]::GetFullPath($EngineManifest)
$engine = Get-Content -Raw -Encoding UTF8 -LiteralPath $enginePath | ConvertFrom-Json
$targets = Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $root ($project.paths.config+'/BuildTargets.json')) | ConvertFrom-Json
. (Join-Path $PSScriptRoot 'Managed-Runtime.ps1')
. (Join-Path $PSScriptRoot 'Project-ModuleOrder.ps1')
$runtime = Get-NexusManagedRuntime $targets
$plans = @(Get-NexusModuleBuildPlan $project $targets $root $Configuration 'Standard' $engine)
$managed = @($plans | Where-Object { $_.language -ceq 'CSharp' -and $_.project -and $_.output })
if(-not $managed.Count) { throw 'This Project has no C# modules.' }
foreach($key in @('association','id','version')) {
    if($project.engine.$key -cne $engine.$key -and ($key -ne 'version' -or $engine.association -cne 'development')) {
        throw "Managed SDK does not match the Project engine ($key)."
    }
}
$sdk = Join-Path ([IO.Path]::GetDirectoryName($enginePath)) $engine.paths.sdk
$framework = if($runtime -ceq 'Mono') { 'net48' } else { 'net10.0' }
$apiSource = Join-Path $sdk "Managed/Reference/$framework"
if($engine.association -ceq 'development') {
    $apiSource = Join-Path ([IO.Path]::GetDirectoryName($enginePath)) "Generated/ManagedReference/$framework"
}
$apiDirectory = Resolve-NexusProjectReference $root 'SDK/Managed'
function Get-ApiHash([string]$Path) {
    # Launcherが継承したPSModulePathに依存せずWindows PowerShellでも照合する。
    $stream = [IO.File]::OpenRead($Path)
    $sha = [Security.Cryptography.SHA256Managed]::new()
    try {
        $bytes = $sha.ComputeHash($stream)
        return [BitConverter]::ToString($bytes) -replace '-'
    }
    finally { $sha.Dispose(); $stream.Dispose() }
}
# 入力と出力を別々に照合し、設定変更や開発用APIの編集、生成物の欠落時だけ再構成する。
$apiNames = @('Nexus.Managed.dll','Nexus.Managed.xml')
$workspaceOutputs = @('.vscode/NexusScripts.sln','.vscode/Nexus.CSharp.code-snippets','Nexus.CSharp.props',
    'Nexus.CSharp.code-workspace') | ForEach-Object { Join-Path $root $_ }
$workspaceOutputs += @($apiNames | ForEach-Object { Join-Path $apiDirectory $_ })
$inputFiles = @($ProjectFile, $enginePath, (Join-Path $root ($project.paths.config+'/BuildTargets.json')),
    $PSCommandPath, (Join-Path $PSScriptRoot 'Managed-Runtime.ps1'), (Join-Path $PSScriptRoot 'Project-ModuleOrder.ps1'),
    (Join-Path $root 'Directory.Build.props'), (Join-Path $root '.vscode/settings.json'))
$inputFiles += @($managed | ForEach-Object { $_.project })
if($engine.association -ceq 'development') {
    $apiProject = Join-Path $sdk 'Managed/Nexus.Managed/Nexus.Managed.csproj'
    $inputFiles += @(Get-ChildItem -LiteralPath ([IO.Path]::GetDirectoryName($apiProject)) -File |
        Where-Object Extension -in @('.cs','.csproj','.props','.targets') | ForEach-Object FullName)
    for($directory = [IO.DirectoryInfo]::new([IO.Path]::GetDirectoryName($apiProject)); $directory; $directory = $directory.Parent) {
        $inputFiles += @('Directory.Build.props','Directory.Build.targets','Directory.Packages.props','global.json','NuGet.Config' |
            ForEach-Object { Join-Path $directory.FullName $_ })
    }
} else {
    $inputFiles += @($apiNames | ForEach-Object { Join-Path $apiSource $_ })
}
function Get-WorkspaceSnapshot([string[]]$Files) {
    return (@($Files | Sort-Object -Unique | ForEach-Object {
        [ordered]@{path=$_; sha256=$(if([IO.File]::Exists($_)) { Get-ApiHash $_ } else { '' })}
    }) | ConvertTo-Json -Depth 4 -Compress)
}
$cache = Join-Path $root 'Intermediate/Managed/Workspace.inputs.json'
$workspaceInputs = Get-WorkspaceSnapshot $inputFiles
$workspaceKey = "$Configuration/$DebugPort/$runtime"
if([IO.File]::Exists($cache) -and -not @($workspaceOutputs | Where-Object { -not [IO.File]::Exists($_) }).Count) {
    try { $saved = [IO.File]::ReadAllText($cache) | ConvertFrom-Json } catch { $saved = $null }
    if($saved.key -ceq $workspaceKey -and $saved.inputs -ceq $workspaceInputs -and
        $saved.outputs -ceq (Get-WorkspaceSnapshot $workspaceOutputs)) {
        return
    }
}
if($engine.association -ceq 'development') {
    $arguments = Get-NexusManagedArguments $runtime
    & dotnet build $apiProject @arguments -c Release --output $apiSource --nologo -v:q
    if($LASTEXITCODE -ne 0) { throw 'Development Managed SDK build failed.' }
}
foreach($name in $apiNames) {
    $source = Join-Path $apiSource $name
    if(-not [IO.File]::Exists($source)) { throw "Managed SDK file missing: $source" }
    $hash = Get-ApiHash $source
    if($engine.association -ceq 'installed') {
        $entry = "$($engine.paths.sdk)/Managed/Reference/$framework/$name".Replace('\','/')
        if($engine.inventory.$entry -ine $hash) { throw "Managed SDK inventory mismatch: $source" }
    }
    $destination = Join-Path $apiDirectory $name
    if([IO.File]::Exists($destination) -and (Get-ApiHash $destination) -eq $hash) { continue }
    [void][IO.Directory]::CreateDirectory($apiDirectory)
    $temporary = $destination + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    try {
        [IO.File]::Copy($source,$temporary)
        if([IO.File]::Exists($destination)) {
            [IO.File]::Replace($temporary,$destination,[System.Management.Automation.Language.NullString]::Value)
        } else {
            [IO.File]::Move($temporary,$destination)
        }
    } finally { [IO.File]::Delete($temporary) }
}
$utf8 = [Text.UTF8Encoding]::new($false)
function Write-Changed([string]$Path,[string]$Value) {
    if([IO.File]::Exists($Path) -and [IO.File]::ReadAllText($Path) -ceq $Value) { return }
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Path)) | Out-Null
    $temporary = $Path + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    try {
        [IO.File]::WriteAllText($temporary,$Value,$utf8)
        if([IO.File]::Exists($Path)) {
            [IO.File]::Replace($temporary,$Path,[System.Management.Automation.Language.NullString]::Value)
        } else {
            [IO.File]::Move($temporary,$Path)
        }
    } finally { [IO.File]::Delete($temporary) }
}
# 言語serverがC++混在slnxの対応状況に依存しない、C#専用の従来形式Solutionを生成する。
# .vscode内に置き、既存のGame.slnx選択やユーザーのlaunch/settings.jsonを変更しない。
$solution = "Microsoft Visual Studio Solution File, Format Version 12.00`r`n# Visual Studio Version 17`r`n"
$ids = @()
foreach($item in $managed) {
    $relative = $item.project.Substring($root.Length+1).Replace('/','\')
    $sha = [Security.Cryptography.SHA256Managed]::new()
    try { $hash = $sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($relative)) } finally { $sha.Dispose() }
    $id = ([guid]::new([byte[]]$hash[0..15])).ToString().ToUpperInvariant()
    $ids += $id
    $solution += 'Project("{FAE04EC0-301F-11D3-BF4B-00C04F79EFBC}") = "'+[IO.Path]::GetFileNameWithoutExtension($relative)+'", "..\'+$relative+'", "{'+$id+'}"'+"`r`nEndProject`r`n"
}
$solution += "Global`r`n`tGlobalSection(SolutionConfigurationPlatforms) = preSolution`r`n"
$solutionConfigurations = @('Debug','Develop','Release')
foreach($config in $solutionConfigurations) {
    $solution += "`t`t${config}|Any CPU = ${config}|Any CPU`r`n"
}
$solution += "`tEndGlobalSection`r`n`tGlobalSection(ProjectConfigurationPlatforms) = postSolution`r`n"
foreach($id in $ids) {
    foreach($config in $solutionConfigurations) {
        $solution += "`t`t{$id}.${config}|Any CPU.ActiveCfg = ${config}|Any CPU`r`n`t`t{$id}.${config}|Any CPU.Build.0 = ${config}|Any CPU`r`n"
    }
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
$props = '<Project><PropertyGroup Condition="&apos;$(MSBuildProjectExtension)&apos;==&apos;.csproj&apos;"><DebugType>portable</DebugType><DebugSymbols>true</DebugSymbols><Optimize Condition="&apos;$(Configuration)&apos;!=&apos;Release&apos;">false</Optimize><AssemblySearchPath_UseCandidateAssemblyFiles>false</AssemblySearchPath_UseCandidateAssemblyFiles><BaseIntermediateOutputPath Condition="&apos;$(NexusManagedIntermediateRoot)&apos;==&apos;&apos;">$(MSBuildThisFileDirectory)Intermediate/Managed/$(MSBuildProjectName)/</BaseIntermediateOutputPath><NexusManagedApiPath Condition="&apos;$(NexusManagedApiPath)&apos;==&apos;&apos;">$(MSBuildThisFileDirectory)SDK/Managed/Nexus.Managed.dll</NexusManagedApiPath></PropertyGroup></Project>'
Write-Changed (Join-Path $root 'Nexus.CSharp.props') $props
$propsPath = Join-Path $root 'Directory.Build.props'
$directoryProps = [xml]::new()
$directoryProps.PreserveWhitespace = $true
$directoryProps.LoadXml($(if([IO.File]::Exists($propsPath)) { [IO.File]::ReadAllText($propsPath) } else { '<Project />' }))
if(-not $directoryProps.SelectSingleNode('//*[local-name()="Import" and @Project="Nexus.CSharp.props"]')) {
    $import = $directoryProps.CreateElement('Import',$directoryProps.DocumentElement.NamespaceURI)
    $import.SetAttribute('Project','Nexus.CSharp.props')
    [void]$directoryProps.DocumentElement.AppendChild($import)
    Write-Changed $propsPath $directoryProps.OuterXml
}
foreach($item in $managed) {
    # 旧テンプレートの参照だけを移行し、ユーザー独自の参照とその他のXMLを保持する。
    $document = [xml]::new()
    $document.PreserveWhitespace = $true
    $document.Load($item.project)
    $changed = $false
    foreach($node in $document.SelectNodes('//*[local-name()="NexusManagedApiPath" or (local-name()="HintPath" and parent::*[local-name()="Reference" and @Include="Nexus.Managed"])]')) {
        if($node.InnerText.Replace('\','/') -ceq '$(MSBuildThisFileDirectory)Build/Bin/x64/$(Configuration)/Managed/Nexus.Managed.dll') {
            $node.InnerText = '$(NexusManagedApiPath)'
            if($node.LocalName -eq 'NexusManagedApiPath') {
                $node.InnerText = '$(MSBuildThisFileDirectory)SDK/Managed/Nexus.Managed.dll'
            }
            $changed = $true
        }
    }
    if($changed) { Write-Changed $item.project $document.OuterXml }
}
$settings = [ordered]@{
    'dotnet.defaultSolution' = '.vscode/NexusScripts.sln'
    'dotnet.server.useOmnisharp' = $false
    'dotnet.backgroundAnalysis.compilerDiagnosticsScope' = 'openFiles'
    'editor.renderValidationDecorations' = 'on'
    '[csharp]' = @{ 'editor.quickSuggestions' = @{ other = 'on' }; 'editor.suggestOnTriggerCharacters' = $true }
}
$extensions = @('ms-dotnettools.csharp')
$configurations = @()
if($runtime -ceq 'Mono') {
    $settings['dotnet.preferCSharpExtension'] = $true
    $extensions += 'ms-vscode.mono-debug'
    $configurations += @{ name='Nexus: Attach C# (Mono)'; type='mono'; request='attach'; address='127.0.0.1'; port=$DebugPort }
} else {
    $configurations += @{ name='Nexus: Attach C# (CoreCLR)'; type='coreclr'; request='attach'; processId='${command:pickProcess}' }
}
# フォルダー設定は専用workspaceより優先される。旧generatorと完全に一致する設定だけを移行する。
$settingsPath = Join-Path $root '.vscode/settings.json'
$writeSettings = -not [IO.File]::Exists($settingsPath)
if(-not $writeSettings) {
    $legacy = @{
        'dotnet.defaultSolution' = '.vscode/NexusScripts.sln'
        'omnisharp.defaultLaunchSolution' = '.vscode/NexusScripts.sln'
        'omnisharp.enableRoslynAnalyzers' = $true
        'editor.renderValidationDecorations' = 'on'
        'dotnet.preferCSharpExtension' = $true
        'dotnet.server.useOmnisharp' = $true
        'omnisharp.useModernNet' = $false
    }
    $existingText = [IO.File]::ReadAllText($settingsPath)
    # コメント付きファイルもユーザー編集として保持する。
    if($existingText -notmatch '//|/\*') {
        try {
            $existing = $existingText | ConvertFrom-Json -ErrorAction Stop
            $properties = @($existing.PSObject.Properties)
            $writeSettings = $properties.Count -eq $legacy.Count -and -not @($properties | Where-Object {
                -not $legacy.ContainsKey($_.Name) -or $_.Value -cne $legacy[$_.Name] -or
                    $_.Value.GetType() -ne $legacy[$_.Name].GetType()
            }).Count
        } catch { $writeSettings = $false }
    }
}
if($writeSettings) {
    Write-Changed $settingsPath ($settings | ConvertTo-Json)
}
$buildScript = Join-Path $sdk 'Tools/Project/Build-Game.ps1'
$debugScript = Join-Path $sdk 'Tools/Project/Start-CSharpDebug.ps1'
$commonArgs = @('-NoProfile','-ExecutionPolicy','Bypass','-File')
$workspaceProject = '${workspaceFolder}/' + [IO.Path]::GetFileName($ProjectFile)
$tasks = @(@{label='Nexus: Build Editor';type='process';command='powershell.exe';args=@($commonArgs+$buildScript+@('-ProjectFile',$workspaceProject,'-EngineManifest',$enginePath,'-Configuration',$Configuration));problemMatcher=@('$msCompile');group='build'})
if($runtime -ceq 'Mono') {
    $debugArgs = $commonArgs + $debugScript + @('-ProjectFile',$workspaceProject,'-EngineManifest',$enginePath,'-Configuration',$Configuration,'-DebugPort',"$DebugPort")
    $tasks += @{label='Nexus: Build Runtime';type='process';command='powershell.exe';args=@($tasks[0].args+@('-Kind','Runtime'));problemMatcher=@('$msCompile');group='build'}
    $tasks += @{label='Nexus: Start Editor for C# Debug';type='process';command='powershell.exe';args=@($debugArgs);problemMatcher=@();dependsOn='Nexus: Build Editor'}
    $tasks += @{label='Nexus: Start Runtime for C# Debug';type='process';command='powershell.exe';args=@($debugArgs+@('-Kind','Runtime'));problemMatcher=@();dependsOn='Nexus: Build Runtime'}
}
$workspace = [ordered]@{folders=@(@{path='.'});settings=$settings;extensions=@{recommendations=$extensions};launch=@{version='0.2.0';configurations=$configurations};tasks=@{version='2.0.0';tasks=$tasks}}
$workspacePath = Join-Path $root 'Nexus.CSharp.code-workspace'
Write-Changed $workspacePath ($workspace | ConvertTo-Json -Depth 20)
# 正常完了後だけ記録し、旧形式のプロジェクト参照の移行結果も次回の入力に含める。
$snapshot = [ordered]@{key=$workspaceKey; inputs=(Get-WorkspaceSnapshot $inputFiles); outputs=(Get-WorkspaceSnapshot $workspaceOutputs)}
Write-Changed $cache ($snapshot | ConvertTo-Json -Depth 5 -Compress)
Write-Output "C# workspace: $workspacePath"
