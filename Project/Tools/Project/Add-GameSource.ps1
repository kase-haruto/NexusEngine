param([Parameter(Mandatory=$true)][string]$ProjectFile,[Parameter(Mandatory=$true)][string]$EngineManifest,[Parameter(Mandatory=$true)][string]$ModuleId,[Parameter(Mandatory=$true)][string]$Name,
 [ValidateSet('Behaviour','System','Class','Header','Source')][string]$Kind='Behaviour',
 [string]$Namespace='', [string]$BaseClass='', [string]$BaseHeader='', [string]$RelativeDirectory='', [string]$CloneFrom='', [string]$CloneClass='')
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'Project-ModuleOrder.ps1')
. (Join-Path $PSScriptRoot 'Source-Identifiers.ps1')
$root=[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($ProjectFile))
# Module追加と同じlockを、Project読取からsource公開まで保持する。宣言と生成先の食い違いを防ぐ。
$lock=$null
try {
$lock=[IO.File]::Open((Join-Path $root '.nexus.modules.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
$project=Get-Content -Raw -Encoding UTF8 -LiteralPath $ProjectFile | ConvertFrom-Json
$engine=Get-Content -Raw -Encoding UTF8 -LiteralPath $EngineManifest | ConvertFrom-Json; $templates=Join-Path ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($EngineManifest))) $engine.paths.templates
# Behaviour雛形は共通Root、Demo由来のSystem雛形はSamplesから取得する。
$sampleTemplates=if(Test-Path -LiteralPath (Join-Path $templates 'Samples') -PathType Container) { Join-Path $templates 'Samples' } else { $templates }
if($project.engine.id -cne $engine.id -or $project.engine.association -cne $engine.association -or ($project.engine.version -and $project.engine.version -cne $engine.version)) { throw 'Engine association / version mismatch.' }
$null=@(Get-NexusModuleOrder $project); Assert-NexusRuntimeModules $project
if($Name -cnotmatch '\A[A-Za-z][A-Za-z0-9_]{0,63}\z' -or $Name -imatch '\A(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\z') { throw 'Invalid source identifier.' }
$keywords='abstract alignas alignof and and_eq as asm auto base bitand bitor bool break byte case catch char char8_t char16_t char32_t checked class compl concept const consteval constexpr constinit const_cast continue co_await co_return co_yield decimal decltype default delegate delete do double dynamic_cast else enum event explicit export extern false finally fixed float for foreach friend goto if implicit in inline int interface internal is lock long mutable namespace new noexcept not not_eq null nullptr object operator or or_eq out override params private protected public readonly ref register reinterpret_cast requires return sbyte sealed short signed sizeof stackalloc static static_assert static_cast string struct switch template this thread_local throw true try typedef typeid typename uint ulong unchecked union unsafe unsigned ushort using virtual void volatile wchar_t while xor xor_eq'.Split(' ')
if($Name -cin $keywords) { throw 'Source name cannot be a C++ / C# keyword.' }
$module=@($project.modules | Where-Object { $_.id -ceq $ModuleId }); if($module.Count -ne 1) { throw 'Select an existing Module.' }; $module=$module[0]
$directory=[IO.Path]::GetFullPath((Join-Path $root $module.path)); if(-not $directory.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase) -or -not [IO.Directory]::Exists($directory)) { throw 'Invalid Module Source directory.' }
$cursor=$directory; while($cursor -and $cursor.Length -ge $root.Length) { if((Get-Item -Force -LiteralPath $cursor).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Source cannot traverse a reparse point.' }; $cursor=[IO.Path]::GetDirectoryName($cursor) }
# 入力をidentifier/pathとして検証し、コード文字列やModule外の書込先を受け付けない。
foreach($qualified in @($Namespace,$BaseClass)) {
 if($qualified -and $qualified -cnotmatch '\A[A-Za-z_][A-Za-z0-9_]*(?:(?:::|\.)[A-Za-z_][A-Za-z0-9_]*)*\z') { throw 'Invalid namespace or base type.' }
}
if($BaseHeader -and ($BaseHeader -match '["<>\r\n]' -or [IO.Path]::IsPathRooted($BaseHeader) -or $BaseHeader.Split('/','\') -contains '..')) { throw 'Invalid base header.' }
$moduleDirectory=$directory
if($RelativeDirectory) {
 if([IO.Path]::IsPathRooted($RelativeDirectory)) { throw 'Choose a Module-relative source directory.' }
 $directory=[IO.Path]::GetFullPath((Join-Path $directory $RelativeDirectory))
 if(-not $directory.StartsWith($moduleDirectory+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Source directory must stay inside the Module.' }
 $cursor=$directory
 while($cursor -and $cursor.Length -ge $moduleDirectory.Length) {
  if((Test-Path -LiteralPath $cursor) -and ((Get-Item -Force -LiteralPath $cursor).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Source cannot traverse a reparse point.' }
  $cursor=[IO.Path]::GetDirectoryName($cursor)
 }
 $RelativeDirectory=$directory.Substring($moduleDirectory.Length+1)
 if($RelativeDirectory -match '[<>:"|?*\x00-\x1f]' -or $RelativeDirectory.Split('\') -match '[. ]$') {
  throw 'Invalid Module-relative source directory.'
 }
}
$cloneFile=$null
if($CloneFrom) {
 $cloneFile=[IO.Path]::GetFullPath((Join-Path $moduleDirectory $CloneFrom))
 if(-not $cloneFile.StartsWith($moduleDirectory+'\',[StringComparison]::OrdinalIgnoreCase) -or -not [IO.File]::Exists($cloneFile) -or $CloneClass -cnotmatch '\A[A-Za-z][A-Za-z0-9_]{0,63}\z') { throw 'Invalid clone source or class.' }
 $cursor=$cloneFile
 while($cursor -and $cursor.Length -ge $moduleDirectory.Length) {
  if((Get-Item -Force -LiteralPath $cursor).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Clone cannot traverse a reparse point.' }
  $cursor=[IO.Path]::GetDirectoryName($cursor)
 }
}
if($Kind -cin @('Class','Header','Source')) {
 if($module.language -ceq 'CSharp' -and $Kind -cne 'Class') { throw 'C# supports Class or Behaviour.' }
 $writes=@{}
 if($module.language -ceq 'CSharp') {
  $ns=if($Namespace) { 'namespace '+$Namespace.Replace('::','.')+";`n`n" } else { '' }
  $base=if($BaseClass) { ' : '+$BaseClass.Replace('::','.') } else { '' }
  $writes[(Join-Path $directory ($Name+'.cs'))]=$ns+"// 通常のクラスです。Component登録は行いません。`npublic class $Name$base`n{`n}`n"
 } else {
  $ns=if($Namespace) { 'namespace '+$Namespace.Replace('.','::')+" {`n" } else { '' }
  $end=if($Namespace) { "}`n" } else { '' }
  $include=if($BaseHeader) { '#include "'+$BaseHeader+'"'+"`n" } else { '' }
  $base=if($BaseClass) { ' : public '+$BaseClass.Replace('.','::') } else { '' }
  if($Kind -cne 'Source') {
   $members=if($Kind -ceq 'Class') { "public:`n    $Name();`n" } else { '' }
   $writes[(Join-Path $directory ($Name+'.h'))]="#pragma once`n"+$include+"`n"+$ns+"// ゲーム固有の状態と宣言を置きます。`nclass $Name$base {`n$members};`n"+$end
  }
  if($Kind -ceq 'Class') { $writes[(Join-Path $directory ($Name+'.cpp'))]='#include "'+$Name+'.h"'+"`n`n"+$ns+"$Name"+'::'+"$Name() {`n    // 初期状態の準備をここへ記述します。`n}`n"+$end }
  if($Kind -ceq 'Source') { $writes[(Join-Path $directory ($Name+'.cpp'))]=$ns+"// 関数の定義をここへ記述します。`n"+$end }
 }
 if($cloneFile) {
  foreach($path in @($writes.Keys)) {
   $original=[IO.Path]::ChangeExtension($cloneFile,[IO.Path]::GetExtension($path))
   if(-not [IO.File]::Exists($original)) { throw 'Clone source pair is missing.' }
   $body=Rename-NexusSourceIdentifier ([IO.File]::ReadAllText($original)) $CloneClass $Name
   $body=$body.Replace('"'+[IO.Path]::GetFileNameWithoutExtension($cloneFile)+'.h"','"'+$Name+'.h"')
   $body=[regex]::Replace($body,'(ScriptType(?:Attribute)?\("[^"]*)'+[regex]::Escape($CloneClass)+'("\))','$1'+$Name+'$2')
   $writes[$path]=$body
  }
 }
 foreach($path in $writes.Keys) { if(Test-Path -LiteralPath $path) { throw 'Source already exists.' } }
 $created=@()
 $staged=@{}
 try {
  # ファイルをすべて書き切ってから公開し、片方の書き込み失敗でペアが公開されることを防ぐ。
  [IO.Directory]::CreateDirectory($directory) | Out-Null
  foreach($entry in $writes.GetEnumerator()) {
   $temporary=$entry.Key+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
   $staged[$entry.Key]=$temporary
   [IO.File]::WriteAllText($temporary,$entry.Value,[Text.UTF8Encoding]::new($false))
  }
  foreach($path in $staged.Keys) {
   [IO.File]::Move($staged[$path],$path)
   $created+=,$path
  }
 } catch { foreach($file in $created) { if([IO.File]::ReadAllText($file) -ceq $writes[$file]) { [IO.File]::Delete($file) } }; throw }
 finally { foreach($temporary in $staged.Values) { [IO.File]::Delete($temporary) } }
 Write-Output ('Source created: '+$Name); return
}
if($module.language -ceq 'CSharp') {
 if($Name -cin @('OnCreate','OnEnable','OnUpdate','OnDisable','OnDestroy')) { throw 'Behaviour name conflicts with a generated member.' }
 # SDK型と同名のBehaviourを生成すると、このファイルや同じnamespaceの短い型参照を隠す。
 if($Name -cin @('ScriptBehaviour','ScriptType','ScriptTypeAttribute','Expose','ExposeAttribute')) {
  throw 'Choose a Behaviour name that does not match a Nexus.Managed scripting type.'
 }
 $namespace=if($Namespace) { $Namespace.Replace('::','.') } else { 'NexusGameScripts.M'+(Get-NexusModuleCodeIdentifier $ModuleId) }
 # 旧生成のModule.Behaviour等と衝突しない系列を使う。保存済みScript IDは書き換えない。
 $text=[IO.File]::ReadAllText((Join-Path $templates 'Behaviour/CSharp.cs.in')).Replace('@NAMESPACE@',$namespace).Replace('@CLASS@',$Name).Replace('@TYPE_ID@',$ModuleId+'.behaviours.'+$Name)
 if($cloneFile) {
  $text=Rename-NexusSourceIdentifier ([IO.File]::ReadAllText($cloneFile)) $CloneClass $Name
  $text=[regex]::Replace($text,'(ScriptType(?:Attribute)?\(")[^"]+("\))',('$1'+$ModuleId+'.behaviours.'+$Name+'$2'))
 }
 if($BaseClass) {
  # 新旧の雛形または複製元で、対象クラスの既定基底型だけを置き換える。
  $basePattern='(?m)(\bclass\s+'+[regex]::Escape($Name)+'\s*:\s*)(?:global::Nexus\.Managed\.)?ScriptBehaviour\b'
  $text=[regex]::Replace($text,$basePattern,('${1}'+$BaseClass.Replace('::','.')))
 }
 $file=Join-Path $directory ($Name+'.cs'); if(Test-Path -LiteralPath $file) { throw 'Source already exists.' }
 [IO.Directory]::CreateDirectory($directory) | Out-Null
 $temporary=$file+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
 try { [IO.File]::WriteAllText($temporary,$text,[Text.UTF8Encoding]::new($false)); [IO.File]::Move($temporary,$file) }
 finally { if([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) } }
} else {
 if($Kind -ceq 'Behaviour') {
  & (Join-Path $PSScriptRoot 'Add-NativeBehaviour.ps1') -Directory $moduleDirectory -Templates $templates -ModuleId $ModuleId -Name $Name -Namespace $Namespace -BaseClass $BaseClass -BaseHeader $BaseHeader -RelativeDirectory $RelativeDirectory -CloneFrom $CloneFrom -CloneClass $CloneClass
  Write-Output ('C++ Behaviour created: '+$Name+'. Build and restart the Host, then attach the Behaviour in Details.')
  return
 }
 # 既存scaffoldのstate型・System ID・メンバと同名の型を作ると、コンパイルまたは登録で衝突する。
 if($Name -cmatch '\A(Nexus|NEXUS_)' -or $Name -cin @('std','NativeMover','GameComponents','RegisterNativeMover','ConnectNativeMover','ConnectSettings','CrowdSimulation','GameState','TargetRequest','NativeCombat','Target','Descriptor','Update','SetTarget','game_','world_','targets_','settings_','settingsType_','RegisterCrowdBinding','RebindCrowdBinding','InvokeCrowdSetTarget','CrowdPatchContract')) { throw 'Native System name conflicts with the Public API or scaffold.' }
 # 既存の明示V2登録を持つ生成scaffoldだけを拡張する。任意C++を解析・自動Bindingしない。
 $main=Join-Path $directory 'Main.cpp'; $before=[IO.File]::ReadAllBytes($main); $text=[Text.Encoding]::UTF8.GetString($before).TrimStart([char]0xfeff)
 $anchor='RegisterCrowdBinding(*context)'
 if(-not $text.Contains($anchor) -or -not $text.Contains('return RebindCrowdBinding(*context);')) { throw 'Native System creation requires the explicit scaffold registration contract; no files changed.' }
 if(-not $text.Contains('const auto registered = RegisterCrowdBinding(*context); if(registered != NEXUS_GAME_OK) return registered;') -and -not $text.Contains('return RegisterCrowdBinding(*context);')) { throw 'Native registration statement was customized. Register the System / Binding explicitly; no files changed.' }
 $writes=@{}
 foreach($file in @('CrowdSimulationSystem.h','CrowdSimulationSystem.cpp','CrowdBinding.h')) {
  # 一度だけ置換し、CrowdAgent等の新しい名前を次の置換で再加工しない。
  $body=[regex]::Replace([IO.File]::ReadAllText((Join-Path $sampleTemplates ('NativeModule/'+$file+'.in'))),'CrowdSimulationSystem|CrowdSimulation|Crowd',$Name)
  $body=$body.Replace('{"'+$Name+'", 15}','{"'+$Name+'", '+$Name.Length+'}')
  $target=$(if($file -eq 'CrowdBinding.h') { $Name+'Binding.h' } else { $file.Replace('CrowdSimulationSystem',$Name) })
  $path=Join-Path $directory $target; if(Test-Path -LiteralPath $path) { throw 'Native source already exists.' }; $writes[$path]=$body
 }
 # 明示SetTargetサンプルと同じ署名のFacadeだけを生成する。任意C++型の自動公開ではない。
 $managed=@($project.modules | Where-Object { $_.language -ceq 'CSharp' } | Select-Object -First 1)
 if($managed.Count) {
  $managedRoot=[IO.Path]::GetFullPath((Join-Path $root $managed[0].path))
  if(-not $managedRoot.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase) -or -not [IO.Directory]::Exists($managedRoot)) { throw 'Invalid Managed source directory.' }
  $cursor=$managedRoot; while($cursor -and $cursor.Length -ge $root.Length) { if((Get-Item -Force -LiteralPath $cursor).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Managed Source cannot traverse a reparse point.' }; $cursor=[IO.Path]::GetDirectoryName($cursor) }
  # 先に元のtokenを分離する。Module IDがCrowdSimulationでもSystem名へ誤変換しない。
  $facade=[IO.File]::ReadAllText((Join-Path $sampleTemplates 'Hybrid/CrowdSimulation.cs.in')).Replace('"NativeCombat"','"@NEXUS_MODULE_ID@"').Replace('"CrowdSimulation"','"@NEXUS_SYSTEM_ID@"').Replace('class CrowdSimulation','class @NEXUS_FACADE_CLASS@')
  $facade=$facade.Replace('@NEXUS_MODULE_ID@',$ModuleId).Replace('@NEXUS_SYSTEM_ID@',$Name).Replace('@NEXUS_FACADE_CLASS@',$Name)
  $path=Join-Path $managedRoot ($Name+'.cs'); if(Test-Path -LiteralPath $path) { throw 'Managed facade already exists.' }; $writes[$path]=$facade
 }
 $text='#include "'+$Name+'Binding.h"'+"`r`n"+$text
 $text=$text.Replace('const auto registered = RegisterCrowdBinding(*context); if(registered != NEXUS_GAME_OK) return registered;', 'const auto registered = RegisterCrowdBinding(*context); if(registered != NEXUS_GAME_OK) return registered;'+"`r`n"+'    const auto extra'+$Name+' = Register'+$Name+'Binding(*context); if(extra'+$Name+' != NEXUS_GAME_OK) return extra'+$Name+';')
 # Hybrid形式も明示的な既存returnを順次登録へ置換する。
 $text=$text.Replace('return RegisterCrowdBinding(*context);','const auto extra'+$Name+' = Register'+$Name+'Binding(*context); if(extra'+$Name+' != NEXUS_GAME_OK) return extra'+$Name+'; return RegisterCrowdBinding(*context);')
 $text=$text.Replace('return RebindCrowdBinding(*context);','const auto rebind'+$Name+' = Rebind'+$Name+'Binding(*context); if(rebind'+$Name+' != NEXUS_GAME_OK) return rebind'+$Name+'; return RebindCrowdBinding(*context);')
 $created=@()
 try {
  if([Convert]::ToBase64String([IO.File]::ReadAllBytes($main)) -cne [Convert]::ToBase64String($before)) { throw 'Concurrent Native source modification.' }
  foreach($entry in $writes.GetEnumerator()) {
   # 途中まで書かれたcppを公開しない。新規名へのmoveだけを許し、別の編集者のファイルは上書きしない。
   $temporary=$entry.Key+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
   try { [IO.File]::WriteAllText($temporary,$entry.Value,[Text.UTF8Encoding]::new($false)); [IO.File]::Move($temporary,$entry.Key); $created+=$entry.Key }
   finally { if([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) } }
  }
  if([Convert]::ToBase64String([IO.File]::ReadAllBytes($main)) -cne [Convert]::ToBase64String($before)) { throw 'Concurrent Native source modification before commit.' }
  $temporary=$main+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
  # Windows PowerShellでは$nullが空文字へ変換されるため、backupなしを明示するNullStringを渡す。
  try { [IO.File]::WriteAllText($temporary,$text,[Text.UTF8Encoding]::new($false)); [IO.File]::Replace($temporary,$main,[System.Management.Automation.Language.NullString]::Value) }
  finally { if([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) } }
 } catch { foreach($file in $created) { if([IO.File]::Exists($file) -and [IO.File]::ReadAllText($file) -ceq $writes[$file]) { [IO.File]::Delete($file) } }; throw }
}
if($module.language -ceq 'Cpp') { Write-Output ('Native System created: '+$Name+'. Run a full Standard Build and restart the Host; new registration / headers require a fresh Module lifecycle.') }
else { Write-Output ('Behaviour created: '+$Name+'. Build or Reload C# using the common Project commands.') }
} catch {
 # エディタがPowerShellの表示形式に依存せず原因を取り出せるようにする。
 [Console]::WriteLine('NEXUS_SOURCE_ERROR: '+$_.Exception.Message)
 throw
} finally { if($lock) { $lock.Dispose() } }
