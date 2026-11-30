param(
 [Parameter(Mandatory=$true)][string]$Directory,
 [Parameter(Mandatory=$true)][string]$Templates,
 [Parameter(Mandatory=$true)][string]$ModuleId,
 [Parameter(Mandatory=$true)][string]$Name,
 [string]$Namespace='', [string]$BaseClass='', [string]$BaseHeader='', [string]$RelativeDirectory='', [string]$CloneFrom='', [string]$CloneClass=''
)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'Source-Identifiers.ps1')
# Add-GameSourceがModule検証と共有lockを保持したまま呼ぶ内部生成処理。
if($Name -cnotmatch '\A[A-Za-z][A-Za-z0-9_]{0,63}\z' -or $Name -cmatch '\A(Nexus|NEXUS_)' -or
 $Name -cin @('std','NativeMover','CrowdSimulationSystem','CrowdSimulation','GameComponents','GameState','NativeCombat',
 'OnCreate','OnEnable','OnUpdate','OnFixedUpdate','OnDisable','OnDestroy','context_','RegisterGeneratedBehaviours','ConnectGeneratedBehaviours')) {
 throw 'Behaviour name conflicts with a lifecycle member or the Native scaffold.'
}
$directoryPath=[IO.Path]::GetFullPath($Directory)
$utf8=[Text.UTF8Encoding]::new($false)
$locations=@{}
$metadataFromHeaders=$false
$before=[Collections.Generic.Dictionary[string,object]]::new([StringComparer]::OrdinalIgnoreCase)
$originalBytes=[Collections.Generic.Dictionary[string,byte[]]]::new([StringComparer]::OrdinalIgnoreCase)
$writes=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
function Original([string]$Name) {
 $path=Join-Path $directoryPath $Name
 if(-not $before.ContainsKey($path)) {
  if([IO.File]::Exists($path)) {
   if((Get-Item -Force -LiteralPath $path).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Generated source cannot be a reparse point.' }
   $originalBytes[$path]=[IO.File]::ReadAllBytes($path)
   $before[$path]=[Text.Encoding]::UTF8.GetString($originalBytes[$path]).TrimStart([char]0xfeff)
  } elseif([IO.Directory]::Exists($path)) { throw "A directory occupies the generated file: $Name" }
  else { $before[$path]=$null }
 }
 return $before[$path]
}
function Plan([string]$File,[string]$Text,[bool]$New=$false) {
 $old=Original $File
 if($New -and $null -ne $old) { throw "Source already exists: $File" }
 $writes[(Join-Path $directoryPath $File)]=$Text
}
function CppString([string]$Value) { return '"'+$Value.Replace('\','\\').Replace('"','\"')+'"' }
function Registry([string[]]$Names) {
 $types=@(); $includes=''; $register=''; $connect=''
 $propertyIncludes=''; $propertyFallbacks=''; $metadataParts=@()
 foreach($class in $Names) {
  $header=if($locations.ContainsKey($class)) { $locations[$class] } else { $class+'.h' }
  $source=[IO.Path]::ChangeExtension($header,'.cpp').Replace('\','/')
  $typeId=$ModuleId+'.behaviours.'+$class
  $types+=,[ordered]@{id=$typeId;fullName=$ModuleId+'.'+$class;version=1;aliases=@();properties=@(
   [ordered]@{id='enabled';label='Enabled';aliases=@();kind='Bool';default=$true});sourceFiles=@($header,$source)}
  if($metadataFromHeaders) {
   # クラスの公開値を通常のNative Metadataへ合成する。旧ヘッダーはEnabledだけを維持する。
   $macro='NEXUS_BEHAVIOUR_PROPERTIES_'+$class
   $propertyIncludes+='#include "'+$header+'"'+"`n"
   $propertyFallbacks+="#ifndef $macro`n#define $macro `"`"`n#endif`n"
   $typeJson=ConvertTo-Json -InputObject $types[-1] -Depth 10 -Compress
   $boundary=$typeJson.IndexOf('],"sourceFiles":',[StringComparison]::Ordinal)
   $metadataParts+=((CppString (','+$typeJson.Substring(0,$boundary)))+' '+$macro+' '+(CppString ($typeJson.Substring($boundary))))
  }
  $includes+='#include "'+$header+'"'+"`n"
  $system='behaviour.'+$class
  $systemLiteral=CppString $system; $typeLiteral=CppString $typeId
  $register+=@"
    {
        const auto descriptor = NexusGame::EntityBehaviourSystem<$class>::Descriptor({$systemLiteral, $($system.Length)});
        uint64_t system = 0;
        const auto status = registration.systems.add(registration.scope, &descriptor, &system);
        if(status != NEXUS_GAME_OK) {
            return status;
        }
    }

"@
  $connect+=@"
    {
        uint64_t system = 0;
        auto status = registration.systems.find(registration.scope, {$systemLiteral, $($system.Length)}, 1, &system);
        if(status != NEXUS_GAME_OK) {
            return status;
        }
        status = registration.systems.access(registration.scope, system, [](void* state, void* user) noexcept -> NexusGameStatus {
            static constexpr char type[] = $typeLiteral;
            return NexusGame::EntityBehaviourSystem<$class>::Connect(state,
                *static_cast<const NexusGameServicesContextV1*>(user), {type, sizeof(type) - 1});
        }, const_cast<NexusGameServicesContextV1*>(&services));
        if(status != NEXUS_GAME_OK) {
            return status;
        }
    }

"@
 }
 $json=','+(($types | ForEach-Object { ConvertTo-Json -InputObject $_ -Depth 10 -Compress }) -join ',')
 if([Text.Encoding]::UTF8.GetByteCount($json) -gt 60000) { throw 'Generated Behaviour metadata exceeds the supported source size.' }
 $metadataLiteral=CppString $json
 if($metadataFromHeaders) { $metadataLiteral=$metadataParts -join " \`n    " }
 $header=@"
// Nexus generated Behaviour registry v1. Edit the Behaviour .h/.cpp files instead.
#pragma once
#include <Nexus/NativeGameSystemApi.h>
#include <Nexus/GameServices.h>
$propertyIncludes$propertyFallbacks#define NEXUS_GENERATED_BEHAVIOUR_METADATA $metadataLiteral
NexusGameStatus RegisterGeneratedBehaviours(const NexusNativeSystemsRegistrationV1& registration) noexcept;
NexusGameStatus ConnectGeneratedBehaviours(const NexusNativeSystemsRegistrationV1& registration, const NexusGameServicesContextV1& services) noexcept;
"@
 $source=@"
// Nexus generated Behaviour registry v1. Do not put gameplay logic in this file.
#include "NexusGeneratedBehaviours.h"
$includes
// Register each Entity Behaviour with the existing scheduler; no separate ECS is created.
NexusGameStatus RegisterGeneratedBehaviours(const NexusNativeSystemsRegistrationV1& registration) noexcept {
$register    return NEXUS_GAME_OK;
}

// Borrow the Module's services for the lifetime already managed by its loader.
NexusGameStatus ConnectGeneratedBehaviours(const NexusNativeSystemsRegistrationV1& registration, const NexusGameServicesContextV1& services) noexcept {
$connect    return NEXUS_GAME_OK;
}
"@
 return @{Header=$header;Source=$source}
}
$main=Original 'Main.cpp'; $components=Original 'GameComponents.h'
if($null -eq $main -or $null -eq $components -or -not $main.Contains('RegisterCrowdBinding(*context)')) {
 throw 'Entity Behaviour creation requires a Native Game Module. Add a C++ Module in the Project panel first. No files changed.'
}
$configuration=Original 'NexusGeneratedBehaviours.json'
$names=@()
if($null -ne $configuration) {
 $saved=$configuration | ConvertFrom-Json
 if($saved.schemaVersion -notin @(1,2) -or $saved.moduleId -cne $ModuleId -or @($saved.classes).Count -ge 254) { throw 'Invalid or full generated Behaviour registry.' }
 $metadataFromHeaders=$saved.schemaVersion -eq 2
 if($saved.PSObject.Properties['locations']) { foreach($entry in $saved.locations.PSObject.Properties) {
  $path=$entry.Value
  if($path -isnot [string] -or $path -cnotmatch '\A(?:[^/\\<>:"|?*\x00-\x1f]+/)*[A-Za-z][A-Za-z0-9_]*\.h\z' -or
      $path.Split('/') -match '[. ]$') { throw 'Invalid registered source path.' }
  $locations[$entry.Name]=$path
 } }
 $names=@($saved.classes)
 foreach($class in $names) {
  if($class -cnotmatch '\A[A-Za-z][A-Za-z0-9_]{0,63}\z') { throw 'Invalid generated Behaviour name.' }
 }
 if(@($names | Select-Object -Unique).Count -ne $names.Count) { throw 'Duplicate generated Behaviour name.' }
 $previous=Registry $names
 if((Original 'NexusGeneratedBehaviours.h') -cne $previous.Header -or (Original 'NexusGeneratedBehaviours.cpp') -cne $previous.Source) {
  throw 'Generated registration files were customized. No files changed; preserve or restore the registry before adding another Behaviour.'
 }
 if(-not $main.Contains('RegisterGeneratedBehaviours(state.systems)') -or -not $main.Contains('ConnectGeneratedBehaviours(') -or
  -not $components.Contains('NEXUS_GENERATED_BEHAVIOUR_METADATA')) { throw 'Generated Behaviour registration hooks were customized. No files changed.' }
} else {
 if($null -ne (Original 'NexusGeneratedBehaviours.h') -or $null -ne (Original 'NexusGeneratedBehaviours.cpp')) { throw 'Untracked Behaviour registry files already exist.' }
 $registerAnchor='return RegisterNativeMover(state.systems);'
 $nativeConnect='const auto status = ConnectNativeMover(systems, *context); if(status != NEXUS_GAME_OK) return status;'
 $hybridConnect='const auto connected = ConnectNativeMover(state.systems, *context); if(connected != NEXUS_GAME_OK) return connected;'
 $metadataAnchor='}]}]}";'
 if(-not $main.Contains($registerAnchor) -or (-not $main.Contains($nativeConnect) -and -not $main.Contains($hybridConnect)) -or
  -not $components.Contains($metadataAnchor) -or $components.Contains('NEXUS_GENERATED_BEHAVIOUR_METADATA')) {
  throw 'Native scaffold registration or metadata was customized. No files changed.'
 }
 $main=$main.Replace($registerAnchor,@'
const auto mover = RegisterNativeMover(state.systems);
    if(mover != NEXUS_GAME_OK) {
        return mover;
    }
    return RegisterGeneratedBehaviours(state.systems);
'@)
 $systems=if($main.Contains($nativeConnect)) { 'systems' } else { 'state.systems' }
 $anchor=if($main.Contains($nativeConnect)) { $nativeConnect } else { $hybridConnect }
 $main=$main.Replace($anchor,$anchor+"`n"+@"
    const auto behaviours = ConnectGeneratedBehaviours($systems, *context);
    if(behaviours != NEXUS_GAME_OK) {
        return behaviours;
    }
"@)
 $components=$components.Replace('#pragma once',"#pragma once`n"+'#include "NexusGeneratedBehaviours.h"')
 $components=$components.Replace($metadataAnchor,'}]}" NEXUS_GENERATED_BEHAVIOUR_METADATA "]}";')
 Plan 'Main.cpp' $main
 Plan 'GameComponents.h' $components
}
if($names -ccontains $Name) { throw 'Behaviour already exists.' }
foreach($extension in @('h','cpp')) {
 $text=[IO.File]::ReadAllText((Join-Path $Templates ('Behaviour/Native.'+$extension+'.in'))).Replace('@CLASS@',$Name)
 if($CloneFrom) {
  if($names -cnotcontains $CloneClass) { throw 'Choose a registered Native Behaviour to clone.' }
  $original=[IO.Path]::GetFullPath((Join-Path $directoryPath ([IO.Path]::ChangeExtension($CloneFrom,'.'+$extension))))
  if(-not $original.StartsWith($directoryPath+'\',[StringComparison]::OrdinalIgnoreCase) -or -not [IO.File]::Exists($original)) { throw 'Clone source pair is invalid.' }
  $text=Rename-NexusSourceIdentifier ([IO.File]::ReadAllText($original)) $CloneClass $Name
  $text=$text.Replace('NEXUS_BEHAVIOUR_PROPERTIES_'+$CloneClass,'NEXUS_BEHAVIOUR_PROPERTIES_'+$Name)
  $text=$text.Replace('"'+[IO.Path]::GetFileNameWithoutExtension($CloneFrom)+'.h"','"'+$Name+'.h"')
 }
 if($CloneFrom) {
  # clone済みのnamespace/base宣言を保持する。
 } elseif($extension -eq 'h') {
  if($BaseClass) { $text=$text.Replace('class '+$Name+' final {','class '+$Name+' final : public '+$BaseClass.Replace('.','::')+' {') }
  if($BaseHeader) { $text=$text.Replace('#pragma once','#pragma once'+"`n"+'#include "'+$BaseHeader+'"') }
  if($Namespace) {
   $qualified=$Namespace.Replace('.','::')
   $text=$text.Replace('class '+$Name+' final', 'namespace '+$qualified+" {`nclass "+$Name+' final')+"`n}`nusing "+$Name+' = '+$qualified+'::'+$Name+";`n"
  }
 } elseif($Namespace) {
  $qualified=$Namespace.Replace('.','::')
  $anchor='#include "'+$Name+'.h"'
  $text=$text.Replace($anchor,$anchor+"`nnamespace "+$qualified+" {`n")+"`n}`n"
 }
 $relative=if($RelativeDirectory) { $RelativeDirectory.TrimEnd('/','\').Replace('\','/')+'/'+$Name+'.'+$extension } else { $Name+'.'+$extension }
 Plan $relative $text $true
}
if($RelativeDirectory) { $locations[$Name]=$RelativeDirectory.TrimEnd('/','\').Replace('\','/')+'/'+$Name+'.h' }
$names+=,$Name
$metadataFromHeaders=$true
$registry=Registry $names
Plan 'NexusGeneratedBehaviours.h' $registry.Header
Plan 'NexusGeneratedBehaviours.cpp' $registry.Source
$configuration=[ordered]@{schemaVersion=2;moduleId=$ModuleId;classes=@($names)}
if($locations.Count) { $configuration.locations=$locations }
Plan 'NexusGeneratedBehaviours.json' (ConvertTo-Json -InputObject $configuration -Depth 4 -Compress)

$committed=@()
$staged=@{}
try {
 foreach($entry in $writes.GetEnumerator()) {
  $current=if([IO.File]::Exists($entry.Key)) { [IO.File]::ReadAllText($entry.Key) } else { $null }
  if($current -cne $before[$entry.Key]) { throw 'Concurrent source modification; generation cancelled.' }
 }
 foreach($entry in $writes.GetEnumerator()) {
  [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($entry.Key)) | Out-Null
  $temporary=$entry.Key+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
  $staged[$entry.Key]=$temporary
  [IO.File]::WriteAllText($temporary,$entry.Value,$utf8)
 }
 foreach($path in $writes.Keys) {
  if($null -eq $before[$path]) {
   [IO.File]::Move($staged[$path],$path)
  } else {
   if([Convert]::ToBase64String([IO.File]::ReadAllBytes($path)) -cne [Convert]::ToBase64String($originalBytes[$path])) {
    throw 'Concurrent source modification before commit.'
   }
   [IO.File]::Replace($staged[$path],$path,[System.Management.Automation.Language.NullString]::Value)
  }
  $committed+=,$path
 }
} catch {
 for($index=$committed.Count-1;$index -ge 0;$index--) {
  $path=$committed[$index]
  # この処理が書いた内容だけを巻き戻し、途中で利用者が変更したファイルは保持する。
  if([IO.File]::Exists($path) -and [IO.File]::ReadAllText($path) -ceq $writes[$path]) {
   if($null -eq $before[$path]) { [IO.File]::Delete($path) }
   else { [IO.File]::WriteAllBytes($path,$originalBytes[$path]) }
  }
 }
 throw
} finally {
 foreach($temporary in $staged.Values) { [IO.File]::Delete($temporary) }
}
