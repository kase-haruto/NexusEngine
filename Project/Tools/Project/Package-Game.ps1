param(
 [Parameter(Mandatory=$true)][string]$ProjectFile,
 [Parameter(Mandatory=$true)][string]$EngineManifest,
 [Parameter(Mandatory=$true)][string]$OutputDirectory,
 [string]$DotNetRoot='',
 [string[]]$IncludeEngineAsset=@(),
 [string]$DxcPath=''
)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'File-Digest.ps1')
. (Join-Path $PSScriptRoot 'Project-ModuleOrder.ps1')
. (Join-Path $PSScriptRoot 'Managed-Runtime.ps1')
# 読み取った定義とコピー対象を同じhashへ固定する。検証後のBuildで別世代へ入れ替わった入力は公開しない。
$pinned=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
# ファイル内容だけを識別し、DLLロードや実行による検証を行わない。
function Hash([string]$File) { return (Get-NexusFileSha256 $File).ToLowerInvariant() }
# 同じ実体へ別の検証結果を後から上書きしない。Buildの世代混在を明示的な失敗にする。
function Pin-Hash([string]$File,[string]$Digest) {
 $file=[IO.Path]::GetFullPath($File)
 if($Digest -cnotmatch '\A[0-9a-f]{64}\z') { throw 'Invalid Package input hash.' }
 if($pinned.ContainsKey($file) -and $pinned[$file] -cne $Digest) { throw "Conflicting Package input hashes: $file" }
 $pinned[$file]=$Digest
}
function Read-PinnedJson([string]$File) {
 # JSONをparseした後で別の内容をhashしないよう、一回の読取結果を両方に使う。
 $bytes=[IO.File]::ReadAllBytes($File); $hasher=[Security.Cryptography.SHA256]::Create()
 try { $digest=[BitConverter]::ToString($hasher.ComputeHash($bytes)).Replace('-','').ToLowerInvariant() } finally { $hasher.Dispose() }
 Pin-Hash $File $digest
 return ([Text.UTF8Encoding]::new($false,$true).GetString($bytes).TrimStart([char]0xfeff) | ConvertFrom-Json)
}
$projectFilePath=[IO.Path]::GetFullPath($ProjectFile); $root=[IO.Path]::GetDirectoryName($projectFilePath)
$project=Read-PinnedJson $projectFilePath
$engine=Read-PinnedJson $EngineManifest
$engineRoot=[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($EngineManifest))
$null=@(Get-NexusModuleOrder $project); Assert-NexusRuntimeModules $project
if($project.engine.id -cne $engine.id -or $project.engine.association -cne $engine.association -or ($project.engine.version -and $project.engine.version -cne $engine.version)) { throw 'Package Engine identity mismatch.' }
$targetsFile=Resolve-NexusProjectReference $root ($project.paths.config+'/BuildTargets.json')
$targets=Read-PinnedJson $targetsFile
$managedRuntime=Get-NexusManagedRuntime $targets
$modulePlan=@(Get-NexusModuleBuildPlan $project $targets $root $engine.configuration 'Standard' $engine)
function Resolve-In([string]$Base,[string]$Reference) {
 if([IO.Path]::IsPathRooted($Reference)) { throw 'Package reference must be relative.' }
 $path=[IO.Path]::GetFullPath((Join-Path $Base $Reference))
 if(-not $path.StartsWith($Base.TrimEnd('\','/')+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Package reference escapes its root.' }; return $path
}
function Project-Output([string]$Reference) { return Resolve-In $root $Reference.Replace('{configuration}',$engine.configuration) }
function Assert-X64([string]$File) {
 # PE headerを読むだけで、Native DLLをロード・実行しない。
 $stream=[IO.File]::OpenRead($File); $reader=[IO.BinaryReader]::new($stream)
 try {
  if($reader.ReadUInt16() -ne 0x5a4d) { throw 'Runtime dependency is not PE.' }
  $stream.Position=0x3c; $offset=$reader.ReadUInt32(); if($offset -gt $stream.Length-6) { throw 'Invalid PE offset.' }
  $stream.Position=$offset; if($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) { throw 'Package requires Windows x64 native dependencies.' }
 } finally { $reader.Dispose(); $stream.Dispose() }
}
$runtime=Project-Output $targets.runtimeExecutable
$stamp=Read-PinnedJson ($runtime+'.nxbuild')
if($stamp.projectHash -cne $pinned[$projectFilePath]) { throw 'Project changed after Build.' }
if($stamp.targetsHash -cne $pinned[$targetsFile]) { throw 'BuildTargets changed or its hash is missing. Rebuild the Standard Runtime.' }
if(@($targets.moduleProjects | Where-Object { $_ }).Count -ne @($stamp.moduleFiles | Where-Object { $_ }).Count -or @($targets.runtimeDependencies | Where-Object { $_ }).Count -ne @($stamp.runtimeFiles | Where-Object { $_ }).Count) { throw 'Build stamp does not cover all declared dependencies.' }
if($stamp.schemaVersion -ne 1 -or $stamp.projectId -cne $project.projectId -or $stamp.engineId -cne $engine.id -or $stamp.engineVersion -cne $engine.version -or $stamp.association -cne $engine.association -or $stamp.buildId -cne $engine.buildId -or $stamp.configuration -cne $engine.configuration -or $stamp.hostKind -cne 'Runtime' -or ($stamp.PSObject.Properties['buildProfile'] -and $stamp.buildProfile -cne 'Standard') -or $stamp.sha256 -cne (Hash $runtime)) { throw 'Build and verify the Standard Runtime before packaging.' }
Pin-Hash $runtime $stamp.sha256
$bin=[IO.Path]::GetDirectoryName($runtime)
$deployment=Join-Path $bin 'Nexus.modules.json'
if(-not [IO.File]::Exists($deployment)) { throw 'Rebuild the deployment manifest before packaging.' }
$roster=Read-PinnedJson $deployment
if($stamp.deploymentHash -cne $pinned[$deployment]) { throw 'Rebuild the deployment manifest before packaging.' }
if($roster.projectId -cne $project.projectId) { throw 'Module deployment belongs to another Project.' }
if(@($roster.PSObject.Properties | Where-Object { $_.Name -cnotin @('schemaVersion','projectId','native','managedAssembly','staticNative','managedRuntime') }).Count) { throw 'Unsupported Module deployment field.' }
if((Get-NexusManagedRuntime $roster) -cne $managedRuntime) { throw 'Module deployment Runtime differs from BuildTargets.' }
foreach($entry in $roster.native) {
 if($entry.id -isnot [string] -or $entry.path -isnot [string] -or @($entry.PSObject.Properties | Where-Object { $_.Name -cnotin @('id','path') }).Count) { throw 'Invalid Native Module deployment entry.' }
}
foreach($id in $roster.staticNative) { if($id -isnot [string]) { throw 'Invalid static Native Module ID.' } }
foreach($entry in @($stamp.nativeModule)+@($stamp.moduleFiles)+@($stamp.managedFiles)+@($stamp.managedBootstrap)+@($stamp.gameScripts)+@($stamp.runtimeFiles)) {
 if($null -eq $entry) { continue }; $file=Resolve-In $root $entry.path
 if($entry.sha256 -cne (Hash $file)) { throw "Stale deployment: $($entry.path)" }
 Pin-Hash $file $entry.sha256
}
# stampとdeploymentの件数だけでなく、起動するModule IDと配置先も同じ値計画へ結び付ける。
$nativePlan=@($modulePlan | Where-Object { $_.language -ceq 'Cpp' -and $_.output })
$staticPlan=@($modulePlan | Where-Object { $_.language -ceq 'Cpp' -and -not $_.output })
if($roster.schemaVersion -ne 1 -or $roster.native -isnot [Array] -or ($roster.PSObject.Properties['staticNative'] -and $roster.staticNative -isnot [Array]) -or @($roster.native).Count -ne $nativePlan.Count -or @($roster.staticNative | Where-Object { $_ }).Count -ne $staticPlan.Count) { throw 'Module deployment differs from BuildTargets.' }
foreach($module in $nativePlan) {
 $records=@($roster.native | Where-Object { $_.id -ceq $module.id })
 if($records.Count -ne 1 -or $records[0].path -cne [IO.Path]::GetFileName($module.output) -or -not $pinned.ContainsKey($module.output)) { throw "Native deployment differs from BuildTargets: $($module.id)" }
}
foreach($module in $staticPlan) { if(@($roster.staticNative | Where-Object { $_ -ceq $module.id }).Count -ne 1) { throw 'Static Native deployment differs from Project.' } }
if($roster.managedAssembly -cne $(if($targets.gameScripts) { 'Managed/GameScripts.dll' } else { '' })) { throw 'Managed deployment differs from BuildTargets.' }
if($targets.nativeModule) {
 if(-not $stamp.nativeModule -or (Resolve-In $root $stamp.nativeModule.path) -ine (Project-Output $targets.nativeModule)) { throw 'Primary Native DLL stamp differs from BuildTargets.' }
}
if($targets.managedBootstrap) {
 $bootstrap=Project-Output $targets.managedBootstrap
 $required=@($bootstrap,[IO.Path]::ChangeExtension($bootstrap,'.runtimeconfig.json'),[IO.Path]::ChangeExtension($bootstrap,'.deps.json'),(Join-Path $bin 'nethost.dll'))
 if($managedRuntime -ceq 'Mono') { $required=@($bootstrap,[IO.Path]::ChangeExtension($bootstrap,'.deps.json'),(Join-Path $bin 'Mono/bin/mono-2.0-sgen.dll'),(Join-Path $bin 'Mono/lib/mono/4.5/mscorlib.dll'),(Join-Path $bin 'Mono/etc/mono/config')) }
 if($targets.gameScripts) {
  $game=Project-Output $targets.gameScripts
  $required+=@($game,[IO.Path]::ChangeExtension($game,'.deps.json'),[IO.Path]::ChangeExtension($game,'.metadata.json'),(Join-Path $bin 'Managed/Nexus.Managed.dll'),(Join-Path $bin 'Managed/GameScripts.modules.json'))
 }
 foreach($file in $required) { if(-not $pinned.ContainsKey($file)) { throw "Build stamp omits a Managed startup file: $file" } }
}
# 件数だけでは別Module / 別ファイルへの差替えを検出できないため、現在の値計画と照合する。
foreach($module in $modulePlan | Where-Object { -not $_.primary }) {
 $records=@($stamp.moduleFiles | Where-Object { $_.id -ceq $module.id })
 if($records.Count -ne 1 -or (Resolve-In $root $records[0].path) -ine $module.output) { throw "Module stamp differs from BuildTargets: $($module.id)" }
}
$runtimeFiles=@($targets.runtimeDependencies | Where-Object { $_ })
foreach($reference in $runtimeFiles) {
 $expected=Project-Output $reference
 $records=@($stamp.runtimeFiles | Where-Object { (Resolve-In $root $_.path) -ieq $expected })
 if($records.Count -ne 1) { throw 'Runtime dependency stamp differs from BuildTargets.' }
}
$destination=[IO.Path]::GetFullPath($OutputDirectory).TrimEnd('\','/')
if(-not [IO.Path]::IsPathRooted($OutputDirectory)) { throw 'Package output must be absolute.' }
if(Test-Path -LiteralPath $destination) { throw 'Package requires a new output directory.' }
# Project内部やEngine内部へPackageを重ねない。コピーの自己再帰・Source破壊を防ぐ。
foreach($protected in @($root,$engineRoot)) { if($destination -ieq $protected -or $destination.StartsWith($protected.TrimEnd('\','/')+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Package output must be outside Project and Engine roots.' } }
$parent=[IO.Path]::GetDirectoryName($destination); [IO.Directory]::CreateDirectory($parent) | Out-Null
$staging=Join-Path $parent ('.nexus-game-'+[guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($staging) | Out-Null
$copied=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
$copiedCount=0; $copiedBytes=0L
# Editor-only DLL/SDK handling cannot be smuggled through configurable game data or runtime dependency paths.
function Assert-NotEditorPlugin([string]$Source,[string]$Relative) {
 $pluginRoot=[IO.Path]::GetFullPath((Join-Path $root 'EditorPlugins'))
 $sourcePath=[IO.Path]::GetFullPath($Source)
 if($sourcePath -ieq $pluginRoot -or $sourcePath.StartsWith($pluginRoot+'\',[StringComparison]::OrdinalIgnoreCase) -or
    $Relative -match '(^|[\\/])EditorPlugins([\\/]|$)' -or
    [IO.Path]::GetFileName($sourcePath) -in @('EditorPlugin.h','Nexus.EditorPlugin.props','Build-EditorPlugin.ps1')) {
  throw 'Editor Plugin content is excluded from game packages.'
 }
}
function Copy-File([string]$Source,[string]$Relative) {
 Assert-NotEditorPlugin $Source $Relative
 if((Get-Item -Force -LiteralPath $Source).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Package cannot include reparse points.' }
 $target=Resolve-In $staging $Relative; $digest=Hash $Source
 if($pinned.ContainsKey([IO.Path]::GetFullPath($Source)) -and $pinned[[IO.Path]::GetFullPath($Source)] -cne $digest) { throw "Package input changed after validation: $Source" }
 if($copied.ContainsKey($target)) { if($copied[$target] -cne $digest) { throw "Package destination collision: $Relative" }; return }
 $script:copiedCount++; $script:copiedBytes+=(Get-Item -LiteralPath $Source).Length
 if($script:copiedCount -gt 100000 -or $script:copiedBytes -gt 20GB) { throw 'Package exceeds file/size limits.' }
 [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
 [IO.File]::Copy($Source,$target,$false)
 if((Hash $target) -cne $digest) { throw 'Package copy verification failed.' }; $copied[$target]=$digest
}
function Copy-Tree([string]$Source,[string]$Relative,[bool]$ManagedContent=$false) {
 $directory=Get-Item -Force -LiteralPath $Source
 if($directory.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Package data root cannot be a reparse point.' }
 [IO.Directory]::CreateDirectory((Resolve-In $staging $Relative)) | Out-Null
 foreach($item in Get-ChildItem -Force -LiteralPath $Source) {
  if($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Package cannot traverse reparse points.' }
  if(-not $item.PSIsContainer -and ($item.Name -like '*.graph*.ps.dxil.sha256' -or $item.Name.EndsWith('.graph.ps.dxil',[StringComparison]::OrdinalIgnoreCase) -or
   $item.Name.EndsWith('.graph.dynamic.ps.dxil',[StringComparison]::OrdinalIgnoreCase) -or
   $item.Extension -ieq '.nxmattemplate' -or $item.Name.EndsWith('.nxmattemplate.nxmeta',[StringComparison]::OrdinalIgnoreCase))) { continue }
  # The EditorPlugins directory must never enter recursive package data.
  if($item.PSIsContainer -and $item.Name -ieq 'EditorPlugins') { continue }
  if($item.PSIsContainer) { Copy-Tree $item.FullName ($Relative+'/'+$item.Name) $ManagedContent }
  elseif(((-not $ManagedContent) -or $item.Extension -notin @('.cs','.cpp','.vcxproj','.csproj','.pdb','.lib','.obj')) -and $item.Name -ne '.gitkeep') {
   # Managed依存libraryもBuild stampで検証したものだけを配布し、Build後の混入を受け入れない。
   if($ManagedContent -and -not $pinned.ContainsKey($item.FullName)) { throw "Managed file is not covered by the Build stamp: $($item.FullName)" }
   Copy-File $item.FullName ($Relative+'/'+$item.Name)
  }
 }
}
function Cook-MaterialShaders {
 $shaderRoot=Join-Path $staging 'EngineData/Shaders'
 if(-not (Test-Path -LiteralPath (Join-Path $shaderRoot 'Primitive/Primitive.PS.hlsl') -PathType Leaf)) { return }
 if(-not $DxcPath) {
  $sdkBin=Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
  if(Test-Path -LiteralPath $sdkBin -PathType Container) {
   $DxcPath=Get-ChildItem -LiteralPath $sdkBin -Directory |
    Where-Object Name -Match '^\d+\.\d+\.\d+\.\d+$' | Sort-Object {[version]$_.Name} -Descending |
    ForEach-Object { Join-Path $_.FullName 'x64/dxc.exe' } |
    Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
  }
 }
 if(-not $DxcPath -or -not (Test-Path -LiteralPath $DxcPath -PathType Leaf)) {
  throw 'Material shader cooking needs the Windows SDK x64 dxc.exe or -DxcPath.'
 }
 # 複数のPSOで共有するentry/profileは一回だけCookする。カスタムShaderは従来のRuntime経路を維持する。
 $variants=@(
  @('Primitive/Primitive.VS.hlsl','main','vs_6_6'),
  @('Primitive/Primitive.PS.hlsl','main','ps_6_6'),
  @('Primitive/Selection.PS.hlsl','main','ps_6_6'),
  @('Primitive/SelectionComposite.VS.hlsl','main','vs_6_6'),
  @('Primitive/SelectionComposite.PS.hlsl','main','ps_6_6'),
  @('Shadow/Depth.VS.hlsl','main','vs_6_6'),
  @('Shadow/DepthInstanced.VS.hlsl','main','vs_6_6'),
  @('Shadow/DepthMask.PS.hlsl','main','ps_6_6'),
  @('Shadow/Resolve.CS.hlsl','main','cs_6_6'),
  @('RayTracing/Shadow.hlsl','','lib_6_6'),
  @('RayTracing/Optical.hlsl','','lib_6_6'),
  @('Mesh/MeshletAS.hlsl','main','as_6_6'),
  @('Mesh/MeshletMS.hlsl','main','ms_6_6'),
  @('Mesh/MeshletPS.hlsl','main','ps_6_6')
 )
 # Older installed engine packs do not carry the optional native alpha library.
 if(Test-Path -LiteralPath (Join-Path $shaderRoot 'RayTracing/ShadowAlpha.hlsl') -PathType Leaf) {
  $variants+=,@('RayTracing/ShadowAlpha.hlsl','','lib_6_6')
 }
 $temporary=Join-Path $staging '.cooking.dxil'
 try {
  foreach($variant in $variants) {
   $relative,$entry,$profile=$variant
   $source=Resolve-In $shaderRoot $relative
   $arguments=@('-T',$profile,'-O3','-HV','2021','-Werror','-Fo',$temporary)
   if($entry) { $arguments+=@('-E',$entry) }
   & $DxcPath @arguments $source
   if($LASTEXITCODE -ne 0) { throw "Shader cooking failed: $relative ($entry/$profile)" }
   Copy-File $temporary ('EngineData/Shaders/'+$relative+'.'+$entry+'.'+$profile+'.dxil')
  }
 } finally {
  if(Test-Path -LiteralPath $temporary -PathType Leaf) { Remove-Item -LiteralPath $temporary }
 }
}
function Cook-MaterialGraphs {
 $temporary=Join-Path $staging '.material-graph.dxil'
 $directories=@($project.paths.assets,'EngineData/EngineContent')
 $materialFiles=@(foreach($directory in $directories) {
  $contentRoot=Join-Path $staging $directory
  if(Test-Path -LiteralPath $contentRoot -PathType Container) {
   foreach($file in Get-ChildItem -LiteralPath $contentRoot -Filter '*.nxmat*' -Recurse -File) {
    if($file.Extension -cnotin @('.nxmat','.nxmatinstance')) { continue }
    $material=Read-PinnedJson $file.FullName
    if($file.Extension -ceq '.nxmat' -and -not $material.PSObject.Properties['graph']) { continue }
    [pscustomobject]@{ File=$file; Root=$contentRoot; Engine=$directory -ceq 'EngineData/EngineContent' }
   }
  }
 })
 if(-not ($materialFiles | Where-Object { $_.File.Extension -ceq '.nxmat' } | Select-Object -First 1)) { return }
 try {
  foreach($entry in $materialFiles) {
    $file=$entry.File
    if(-not $engine.paths.editor) { throw 'Graph cooking requires an Engine editor executable in the manifest.' }
    $compiler=Resolve-In $engineRoot $engine.paths.editor
    if(-not (Test-Path -LiteralPath $compiler -PathType Leaf)) { throw 'Graph cooking requires the installed Engine editor.' }
    $shaders=Join-Path $staging 'EngineData/Shaders'
    $reference=$file.FullName.Substring($entry.Root.Length+1).Replace([char]92,[char]47)
    if($entry.Engine) { $reference='engine://'+$reference }
    $projectAssets=(Join-Path $staging $project.paths.assets)
    $engineContent=(Join-Path $staging 'EngineData/EngineContent')
    $arguments=@('--cook-material-graph',('"' + $file.FullName + '"'),('"' + $temporary + '"'),('"' + $shaders + '"'),
     ('"' + $projectAssets + '"'),('"' + $engineContent + '"'),('"' + $reference + '"'))
    $process=Start-Process -FilePath $compiler -ArgumentList $arguments -WindowStyle Hidden -PassThru -Wait
    if($process.ExitCode -eq 3) { continue }
    if($process.ExitCode -ne 0) { throw "Material Graph compilation failed: $($file.FullName)" }
    $relative=$file.FullName.Substring($staging.Length+1).Replace([char]92,[char]47)
    Copy-File $temporary ($relative+'.graph.ps.dxil')
    $stamp=$temporary+'.sha256'
    if(Test-Path -LiteralPath $stamp -PathType Leaf) { Copy-File $stamp ($relative+'.graph.ps.dxil.sha256'); Remove-Item -LiteralPath $stamp -Force }
    Remove-Item -LiteralPath $temporary -Force
    if(Test-Path -LiteralPath ($temporary+'.dynamic') -PathType Leaf) {
     Copy-File ($temporary+'.dynamic') ($relative+'.graph.dynamic.ps.dxil')
     $stamp=($temporary+'.dynamic')+'.sha256'
     if(Test-Path -LiteralPath $stamp -PathType Leaf) { Copy-File $stamp ($relative+'.graph.dynamic.ps.dxil.sha256'); Remove-Item -LiteralPath $stamp -Force }
     Remove-Item -LiteralPath ($temporary+'.dynamic') -Force
    }
  }
 } finally {
  if(Test-Path -LiteralPath $temporary -PathType Leaf) { Remove-Item -LiteralPath $temporary -Force }
  if(Test-Path -LiteralPath ($temporary+'.dynamic') -PathType Leaf) { Remove-Item -LiteralPath ($temporary+'.dynamic') -Force }
 }
}
function Copy-ReferencedEngineContent([string]$Data) {
 # LevelとPrefabの保存済み参照を、コピー済みスナップショットから調べる。
 $content=Join-Path $Data 'EngineContent'
 $registryFile=Join-Path $content '.nexusassets.json'
 $registry=if(Test-Path -LiteralPath $registryFile -PathType Leaf) { Read-PinnedJson $registryFile }
 $byId=@{}; $byPath=@{}
 if($registry) {
  if($registry.version -ne 1) { throw 'Unsupported Engine Content registry version.' }
  foreach($asset in $registry.assets.PSObject.Properties) {
   $byId[$asset.Name]=[string]$asset.Value
   $byPath[[string]$asset.Value]=$asset.Name
  }
 }
 $references=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
 foreach($reference in $IncludeEngineAsset) {
  if(-not $reference.StartsWith('engine://',[StringComparison]::Ordinal)) { throw 'IncludeEngineAsset requires an engine:// reference.' }
  $null=$references.Add($reference)
 }
 foreach($directory in @($project.paths.assets,$project.paths.levels)) {
  foreach($file in Get-ChildItem -LiteralPath (Resolve-In $staging $directory) -Recurse -File) {
   if($file.Extension -notin @('.level','.nxlevel','.json','.prefab','.nxprefab')) { continue }
   $document=[IO.File]::ReadAllText($file.FullName)
   foreach($match in [regex]::Matches($document,'"(engine://[^"\r\n]+|project://[^"\r\n]+|editor://[^"\r\n]+|asset://[a-f0-9-]{36}|Textures(?:/|\\{1,2})Develop(?:/|\\{1,2})[^"\r\n]+)\\?"','IgnoreCase')) {
    # Level の Slot 差分は std::quoted の JSON なので、閉じ引用符のエスケープを除く。
    $null=$references.Add($match.Groups[1].Value.TrimEnd([char]92))
   }
  }
 }
 $selected=[ordered]@{}; $aliases=[ordered]@{}
 $seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
 $pending=[Collections.Generic.Queue[string]]::new()
 foreach($reference in ($references | Sort-Object)) { $pending.Enqueue($reference) }
 $assetsRoot=Resolve-In $staging $project.paths.assets
 $required=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
 $unresolved=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
 function Queue-MaterialDependencies($Material,[bool]$EngineScope) {
  $keys=@('textureSet','baseColorTexture','metallicRoughnessTexture','normalTexture','emissiveTexture','occlusionTexture')
  $customSources=@(if($Material.graph -or $Material.nodes) {
   $nodes=@($Material.graph.nodes)+@($Material.nodes)
   if($Material.graph.functions) {
    foreach($function in $Material.graph.functions.PSObject.Properties) { $nodes+=@($function.Value.nodes) }
   }
   foreach($node in $nodes) {
    if($node.type -ceq 'CustomHlsl' -and $node.source) { $node.source }
    if($node.type -ceq 'CustomHlsl' -and $node.raySource) { $node.raySource }
    if($node.type -ceq 'Function' -and $node.function -and
      (-not $Material.graph.functions -or -not $Material.graph.functions.PSObject.Properties[$node.function])) { $node.function }
   }
   if($Material.graph.parameters) {
    foreach($parameter in $Material.graph.parameters.PSObject.Properties) {
     if($parameter.Value.type -ceq 'Texture2D' -and $parameter.Value.default) { $parameter.Value.default }
    }
   }
  })
  $resourceOverrides=@(if($Material.parameters.graphValues) {
   foreach($override in $Material.parameters.graphValues.PSObject.Properties) {
    if($override.Value -is [string] -and $override.Value -and
      $override.Value -cnotin @('LinearRepeat','LinearClamp','PointRepeat','PointClamp')) { $override.Value }
   }
  })
  foreach($dependency in @($Material.parent)+@($keys | ForEach-Object { $Material.parameters.$_ })+$customSources+$resourceOverrides) {
   if(-not $dependency) { continue }
   if($dependency -isnot [string]) { throw 'Material dependency must be a content reference.' }
   if($EngineScope) {
    if($dependency.StartsWith('project://') -or $dependency.StartsWith('editor://')) {
     throw "Engine material depends on non-Engine Content: $dependency"
    }
    if(-not $dependency.StartsWith('engine://')) { $dependency='engine://'+$dependency }
   }
   $null=$required.Add($dependency)
   $pending.Enqueue($dependency)
  }
 }
 # 配布に含まれるマテリアルは、スクリプトからのみ参照される場合も依存を検証する。
 foreach($file in Get-ChildItem -LiteralPath $assetsRoot -Recurse -File | Where-Object Extension -In '.nxmat','.nxmatinstance','.nxpbrset','.nxmatfunc') {
  Queue-MaterialDependencies (Read-PinnedJson $file.FullName) $false
 }
 # Texture2Dのステップキーも、材質と同じ参照規則で配布用スナップショットに含める。
 foreach($file in Get-ChildItem -LiteralPath $assetsRoot -Filter '*.nxanim' -Recurse -File) {
  $animation=Read-PinnedJson $file.FullName
  foreach($track in $animation.tracks) {
   if($track.materialType -cne 'Texture2D') { continue }
   foreach($keyframe in $track.keys) {
    if($keyframe.value -is [string] -and $keyframe.value) {
     $null=$required.Add($keyframe.value)
     $pending.Enqueue($keyframe.value)
    }
   }
  }
 }
 $projectIndexPath=Join-Path $assetsRoot '.nexusassets.json'
 $projectIds=@{}
 if(Test-Path -LiteralPath $projectIndexPath -PathType Leaf) {
  $projectIndex=Read-PinnedJson $projectIndexPath
  foreach($asset in $projectIndex.assets.PSObject.Properties) { $projectIds[$asset.Name]=[string]$asset.Value }
 }
 while($pending.Count -gt 0) {
  $reference=$pending.Dequeue()
  if(-not $seen.Add($reference)) { continue }
  if($reference.StartsWith('editor://',[StringComparison]::OrdinalIgnoreCase)) { throw "Game content references Editor Content: $reference" }
  $explicit=$reference.StartsWith('engine://',[StringComparison]::OrdinalIgnoreCase)
  $key=if($explicit) { $reference.Substring(9) } else { $reference }
  $key=$key -replace '\\+','/'
  $isId=$key.StartsWith('asset://',[StringComparison]::OrdinalIgnoreCase)
  $id=if($isId) { $key.Substring(8) } else { $byPath[$key] }
  if(-not $explicit) {
   $projectRelative=if($isId) { $projectIds[$id] } elseif($key.StartsWith('project://')) { $key.Substring(10) } else { $key }
   if($projectRelative) {
    $projectFile=Resolve-In $assetsRoot $projectRelative
    if(Test-Path -LiteralPath $projectFile -PathType Leaf) {
     continue
    }
   }
  }
  if(-not $id -or -not $byId.ContainsKey($id)) {
   if($explicit) { throw "Engine Content reference was not found: $reference" }
   $null=$unresolved.Add($reference)
   continue
  }
  if($selected.Contains($id)) { continue }
  $relative=$byId[$id]
  $file=Resolve-In $content $relative
  Copy-File $file ('EngineData/EngineContent/'+$relative)
  Copy-File ($file+'.nxmeta') ('EngineData/EngineContent/'+$relative+'.nxmeta')
  $selected[$id]=$relative
  $aliases[$relative.ToLowerInvariant()]=$id
  if([IO.Path]::GetExtension($file) -in @('.nxmat','.nxmatinstance','.nxpbrset','.nxmatfunc')) {
   Queue-MaterialDependencies (Read-PinnedJson $file) $true
  }
 }
 foreach($reference in $required) {
  if($unresolved.Contains($reference)) { throw "Material dependency was not found: $reference" }
 }
 if($selected.Count -gt 0) {
  $index=[ordered]@{version=1;assets=$selected;aliases=$aliases} | ConvertTo-Json -Depth 4
  [IO.File]::WriteAllText((Join-Path $staging 'EngineData/EngineContent/.nexusassets.json'),$index,[Text.UTF8Encoding]::new($false))
 }
}
try {
 Assert-X64 $runtime
 Copy-File $runtime 'Bin/GameRuntime.exe'
 Copy-File $deployment 'Bin/Nexus.modules.json'
 Copy-File $projectFilePath ([IO.Path]::GetFileName($projectFilePath))
 foreach($directory in @($project.paths.assets,$project.paths.levels,$project.paths.config)) {
  $path=Resolve-In $root $directory
  Assert-NotEditorPlugin $path $directory
  $pluginRoot=[IO.Path]::GetFullPath((Join-Path $root 'EditorPlugins'))
  if($pluginRoot.StartsWith($path.TrimEnd('\','/')+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Game data overlaps EditorPlugins.' }
  foreach($code in @($project.paths.source)+@($project.modules | ForEach-Object { $_.path })) { $codePath=Resolve-In $root $code; if($path -ieq $codePath -or $path.StartsWith($codePath+'\',[StringComparison]::OrdinalIgnoreCase) -or $codePath.StartsWith($path+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Game data overlaps Source.' } }
  Copy-Tree $path $directory
 }
 [IO.Directory]::CreateDirectory((Resolve-In $staging $project.paths.source)) | Out-Null
 foreach($module in $project.modules) { Assert-NotEditorPlugin (Resolve-In $root $module.path) $module.path }
 foreach($module in $roster.native) { Copy-File (Resolve-In $bin $module.path) ('Bin/'+$module.path) }
 foreach($dependency in @($engine.runtimeFiles)) {
  $source=Resolve-In $engineRoot $dependency; $deployed=Join-Path $bin ([IO.Path]::GetFileName($source))
  $digest=Hash $source
  if($digest -cne (Hash $deployed)) { throw 'Engine runtime dependency mismatch.' }
  Pin-Hash $source $digest; Pin-Hash $deployed $digest
  Copy-File $deployed ('Bin/'+[IO.Path]::GetFileName($deployed))
 }
 foreach($dependency in $targets.runtimeDependencies) { $file=Project-Output $dependency; Copy-File $file ('Bin/'+[IO.Path]::GetFileName($file)) }
 $data=Resolve-In $engineRoot $engine.paths.data
 Copy-ReferencedEngineContent $data
 # Editorのアイコンや翻訳はRuntime用データと別に配布する。
 foreach($directory in @('Shaders','Resources/Assets/Fonts')) { $source=Join-Path $data $directory; if(Test-Path -LiteralPath $source) { Copy-Tree $source ('EngineData/'+$directory) } }
 if(-not (Test-Path -LiteralPath (Join-Path $staging 'EngineData/Shaders'))) { throw 'Package Engine shaders missing.' }
 Cook-MaterialShaders
 Cook-MaterialGraphs
 $privateRoot=''
 if($targets.managedBootstrap) {
  if($managedRuntime -ceq 'Mono') {
   if($DotNetRoot) { throw 'Mono packaging uses the deployed Mono Runtime; DotNetRoot applies only to CoreCLR.' }
   Assert-X64 (Join-Path $bin 'Mono/bin/mono-2.0-sgen.dll')
   Copy-Tree (Join-Path $bin 'Managed') 'Bin/Managed' $true
   Copy-Tree (Join-Path $bin 'Mono') 'Bin/Mono' $true
  } else {
  Assert-X64 (Join-Path $bin 'nethost.dll')
  Copy-Tree (Join-Path $bin 'Managed') 'Bin/Managed' $true; Copy-File (Join-Path $bin 'nethost.dll') 'Bin/nethost.dll'
  $configuration=Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $bin 'Managed/Nexus.Managed.Bootstrap.runtimeconfig.json') | ConvertFrom-Json
  $framework=$configuration.runtimeOptions.framework
  if(-not $framework -or $framework.name -cne 'Microsoft.NETCore.App' -or $configuration.runtimeOptions.includedFrameworks) { throw 'Only framework-dependent Microsoft.NETCore.App component hosting is supported.' }
  if($DotNetRoot) {
   # component hostingを保ったまま、公式Runtimeのhost / shared配置だけを同梱する。
   $dotnet=[IO.Path]::GetFullPath($DotNetRoot); $required=[version]$framework.version
   $runtimes=@(Get-ChildItem -Directory -LiteralPath (Join-Path $dotnet 'shared/Microsoft.NETCore.App') | Where-Object { $version=$null; [version]::TryParse($_.Name,[ref]$version) -and $version.Major -eq $required.Major -and $version.Minor -eq $required.Minor -and $version -ge $required } | Sort-Object { [version]$_.Name } -Descending)
   if(-not $runtimes.Count) { throw 'Private .NET Runtime does not satisfy runtimeconfig.' }
   $fxr=@(Get-ChildItem -Directory -LiteralPath (Join-Path $dotnet 'host/fxr') | Where-Object { $version=$null; [version]::TryParse($_.Name,[ref]$version) -and $version.Major -eq $required.Major -and [IO.File]::Exists((Join-Path $_.FullName 'hostfxr.dll')) } | Sort-Object { [version]$_.Name } -Descending)[0]
   if(-not $fxr) { throw 'Private hostfxr missing.' }
   Assert-X64 (Join-Path $fxr.FullName 'hostfxr.dll'); Assert-X64 (Join-Path $runtimes[0].FullName 'coreclr.dll')
   Copy-Tree $runtimes[0].FullName ('DotNet/shared/Microsoft.NETCore.App/'+$runtimes[0].Name)
   Copy-Tree $fxr.FullName ('DotNet/host/fxr/'+$fxr.Name)
   foreach($notice in @('LICENSE.txt','ThirdPartyNotices.txt')) { if(Test-Path -LiteralPath (Join-Path $dotnet $notice)) { Copy-File (Join-Path $dotnet $notice) ('DotNet/'+$notice) } }
   $privateRoot='DotNet'
  }
  }
 } elseif($DotNetRoot) { throw 'Private .NET Runtime is only valid for a Managed Project.' }
 $sdk=[IO.Path]::GetFullPath((Join-Path $engineRoot $engine.paths.sdk))
 foreach($notice in @('ThirdParty/DotNetHosting/LICENSE.TXT','ThirdParty/DotNetHosting/UPSTREAM.md')) {
  $file=Join-Path $sdk $notice; if($targets.managedBootstrap -and $managedRuntime -cne 'Mono' -and [IO.File]::Exists($file)) { Copy-File $file ('Notices/DotNetHosting/'+[IO.Path]::GetFileName($file)) }
 }
 # 開発マシンの絶対EngineManifestやBuildログは配布の起動契約に使用しない。
 $inventory=@(); foreach($entry in $copied.GetEnumerator()) { $inventory+=@{path=$entry.Key.Substring($staging.Length+1).Replace('\','/');sha256=$entry.Value} }
 $manifest=@{schemaVersion=1;project=[IO.Path]::GetFileName($projectFilePath);engineData='EngineData';dotnetRoot=$privateRoot;files=@($inventory | Sort-Object path);configuration=$engine.configuration;engineId=$engine.id;engineVersion=$engine.version}
 $manifestText=$manifest | ConvertTo-Json -Depth 12
 if([Text.Encoding]::UTF8.GetByteCount($manifestText) -gt 1MB) { throw 'Package inventory exceeds the Runtime manifest limit.' }
 [IO.File]::WriteAllText((Join-Path $staging 'Bin/NexusGame.package.json'),$manifestText,[Text.UTF8Encoding]::new($false))
 # copy後に定義やstampが変わった場合も新しい配布を成功扱いしない。既存成果物は変更しない。
 foreach($inputFile in $pinned.Keys) { if((Hash $inputFile) -cne $pinned[$inputFile]) { throw "Package input changed before publication: $inputFile" } }
 # すべてのcopyとhash確認後だけ公開する。移動先が途中で作られた場合も上書きしない。
 [IO.Directory]::Move($staging,$destination)
 Write-Output ('Package created: '+(Join-Path $destination 'Bin/GameRuntime.exe'))
} catch {
 # 自分が新規生成したstaging以外は削除しない。検証済み絶対配置だけを対象にする。
 $checked=[IO.Path]::GetFullPath($staging)
 if([IO.Path]::GetDirectoryName($checked) -ieq $parent -and [IO.Path]::GetFileName($checked).StartsWith('.nexus-game-') -and [IO.Directory]::Exists($checked)) { Remove-Item -LiteralPath $checked -Recurse -Force }
 throw
}
