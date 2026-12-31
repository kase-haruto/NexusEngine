param(
    [Parameter(Mandatory=$true)][string]$ProjectFile,
    [Parameter(Mandatory=$true)][string]$EngineManifest,
    [Parameter(Mandatory=$true)][string]$PluginId,
    [ValidateSet('Debug','Release')][string]$Configuration = 'Debug',
    [string]$MSBuildPath
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
# 明示選択したGame内プラグインだけをビルド。Engineの既存DLL/SDKは変更しない。
function Assert-NoReparse([string]$Path) {
    $current = [IO.Path]::GetFullPath($Path)
    while($current) {
        if([IO.File]::Exists($current) -or [IO.Directory]::Exists($current)) {
            $item = Get-Item -LiteralPath $current -Force
            if($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Editor Plugin build path contains a reparse point: $current"
            }
        }
        $current = [IO.Path]::GetDirectoryName($current)
    }
}
function Within([string]$Root,[string]$Relative,[switch]$AllowRoot) {
    if([string]::IsNullOrWhiteSpace($Relative) -or [IO.Path]::IsPathRooted($Relative)) { throw 'Expected a relative path.' }
    $path = [IO.Path]::GetFullPath((Join-Path $Root $Relative))
    if(-not ($AllowRoot -and $path -ieq $Root) -and
        -not $path.StartsWith($Root.TrimEnd('\','/')+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Editor Plugin path escapes its root.' }
    Assert-NoReparse $path
    return $path
}
function Read-Json([string]$Path) {
    Assert-NoReparse $Path
    if(-not [IO.File]::Exists($Path)) { throw "Missing file: $Path" }
    return [IO.File]::ReadAllText($Path) | ConvertFrom-Json
}
function Safe-MsBuildValue([string]$Value) {
    # MSBuildのproperty構文やリスト区切りをパスの中から解釈させない。
    if($Value -match '[%;$@''"`\r\n]') { throw 'Unsupported character in MSBuild path.' }
    return $Value
}
if($PluginId -cnotmatch '\A[a-z][a-z0-9_.-]{0,63}\z' -or $PluginId -match '\.\.' -or ($PluginId -match '[._-]$')) {
    throw 'Invalid Editor Plugin ID.'
}
$projectPath = [IO.Path]::GetFullPath($ProjectFile)
$enginePath = [IO.Path]::GetFullPath($EngineManifest)
if([IO.Path]::GetExtension($projectPath) -ine '.nxproject' -or [IO.Path]::GetExtension($enginePath) -ine '.nxengine') {
    throw 'Select a .nxproject and .nxengine.'
}
$project = Read-Json $projectPath
$engine = Read-Json $enginePath
$crt = if($Configuration -ceq 'Debug') { 'MTd' } else { 'MT' }
if($project.schemaVersion -ne 1 -or $engine.schemaVersion -ne 1 -or
   $engine.configuration -cne $Configuration -or $engine.toolset -cne 'v145' -or
   $engine.runtimeLibrary -cne $crt -or $engine.association -cnotin @('development','installed') -or
   $project.engine.id -cne $engine.id -or $project.engine.association -cne $engine.association -or
   ($project.engine.PSObject.Properties['version'] -and $project.engine.version -and $project.engine.version -cne $engine.version)) {
    throw 'Project/Engine association, toolset, CRT or configuration mismatch.'
}
$projectRoot = [IO.Path]::GetDirectoryName($projectPath)
$engineRoot = [IO.Path]::GetDirectoryName($enginePath)
$sdk = Within $engineRoot $engine.paths.sdk -AllowRoot
$pluginRoot = Within $projectRoot ("EditorPlugins/" + $PluginId)
$manifestPath = Within $pluginRoot 'plugin.json'
$manifest = Read-Json $manifestPath
if($manifest.schemaVersion -ne 1 -or $manifest.id -cne $PluginId -or $manifest.library -isnot [string] -or
    $manifest.library -cnotmatch '\A(?:[A-Za-z0-9_-][A-Za-z0-9_.-]*/)*[A-Za-z0-9_-][A-Za-z0-9_.-]*\.dll\z' -or
    $manifest.library -match '\.\.') {
    throw 'Plugin manifest needs schemaVersion 1, matching ID and relative DLL library using / separators.'
}
$library = Within $pluginRoot $manifest.library
$pluginProject = Within $pluginRoot 'Plugin.vcxproj'
if(-not [IO.File]::Exists($pluginProject)) { throw 'Missing Plugin.vcxproj.' }
foreach($required in @('Public/Nexus/EditorPlugin.h','Build/Nexus.EditorPlugin.props','ThirdParty/imgui/imgui.cpp',
        'ThirdParty/imgui/imgui_draw.cpp','ThirdParty/imgui/imgui_tables.cpp','ThirdParty/imgui/imgui_widgets.cpp')) {
    if(-not [IO.File]::Exists((Within $sdk $required))) { throw "Selected Engine lacks Plugin SDK v1: $required" }
}
if(-not $MSBuildPath) {
    $locator = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if(-not [IO.File]::Exists($locator)) { throw 'Visual Studio Installer/vswhere is required.' }
    $MSBuildPath = @(& $locator -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\amd64\MSBuild.exe')[0]
}
if(-not $MSBuildPath -or -not [IO.Path]::IsPathRooted($MSBuildPath) -or -not [IO.File]::Exists($MSBuildPath)) {
    throw 'x64 MSBuild.exe was not found.'
}
$outDir = [IO.Path]::GetDirectoryName($library)
$intermediate = Within $pluginRoot ("obj/x64/" + $Configuration)
$args = @($pluginProject,'/nologo','/verbosity:minimal','/m:1',"/p:Configuration=$Configuration",'/p:Platform=x64',
    "/p:NexusEngineRoot=$(Safe-MsBuildValue $sdk)","/p:OutDir=$(Safe-MsBuildValue ($outDir+'/'))",
    "/p:IntDir=$(Safe-MsBuildValue ($intermediate+'/'))","/p:TargetName=$(Safe-MsBuildValue ([IO.Path]::GetFileNameWithoutExtension($library)))")
& $MSBuildPath @args
if($LASTEXITCODE -ne 0) { throw "Editor Plugin MSBuild failed: $LASTEXITCODE" }
Assert-NoReparse $library
if(-not [IO.File]::Exists($library)) { throw 'Expected manifest DLL was not produced.' }
Write-Output "Editor Plugin built: $library ($Configuration, x64). Enable/load explicitly in Editor."
