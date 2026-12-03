[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$LegacyFile,
    [Parameter(Mandatory)][string]$Destination
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$utf8 = [System.Text.UTF8Encoding]::new($false)

function Assert-InputId([object]$Value, [string]$Field, [bool]$AllowEmpty = $false) {
    if ($Value -isnot [string] -or (!$AllowEmpty -and !$Value) -or
        $Value -match '[\x00-\x20\x7f]' -or $utf8.GetByteCount($Value) -gt 63) {
        throw "Invalid ${Field} ID."
    }
}

function Assert-BindingInteger([object]$Value, [long]$Maximum, [string]$Field) {
    if (($Value -isnot [int] -and $Value -isnot [long]) -or $Value -lt 0 -or $Value -gt $Maximum) {
        throw "Invalid binding ${Field}."
    }
}

function Write-InputJson([string]$Path, [object]$Value) {
    $json = ConvertTo-Json -InputObject $Value -Depth 12
    [System.IO.File]::WriteAllText($Path, $json + [Environment]::NewLine, $utf8)
}

$source = Get-Item -LiteralPath $LegacyFile
if ($source.PSIsContainer -or $source.Length -gt 1MB) {
    throw 'Expected an InputMap.settings file of at most 1 MiB.'
}

$legacy = Get-Content -LiteralPath $source.FullName -Encoding UTF8 -Raw | ConvertFrom-Json
if ($legacy.version -ne 1 -or $legacy.actions -isnot [array] -or $legacy.actions.Count -gt 32) {
    throw 'Expected version 1 and at most 32 actions.'
}
$actionIds = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
$groups = [System.Collections.Specialized.OrderedDictionary]::new([StringComparer]::Ordinal)
$documents = [ordered]@{}
# Reserve a private name for the legacy actions whose context is empty.
$common = 'LegacyCommon'
$legacyContexts = @($legacy.actions | ForEach-Object { $_.context })
while ($legacyContexts -ccontains $common) {
    $common += '_'
}

foreach ($action in $legacy.actions) {
    Assert-InputId $action.name 'action'
    Assert-InputId $action.context 'context' $true
    if (!$actionIds.Add($action.name)) {
        throw "Duplicate action ID: $($action.name)"
    }
    $type = switch -CaseSensitive ($action.type) {
        'Button' { 0 }
        'Axis1D' { 1 }
        'Axis2D' { 2 }
        default { throw "Unknown action type: $($action.type)" }
    }
    $threshold = [double]$action.deadZone
    if ($null -eq $action.deadZone -or [double]::IsNaN($threshold) -or $threshold -lt 0 -or $threshold -ge 1 -or
        $action.bindings -isnot [array] -or $action.bindings.Count -gt 32) {
        throw "Invalid threshold or binding count for $($action.name)."
    }

    $context = if ($action.context) { $action.context } else { $common }
    if (!$groups.Contains($context)) {
        $groups.Add($context, [System.Collections.Generic.List[object]]::new())
    }
    if ($action.bindings.Count -eq 0) {
        # The new format discovers actions through mappings. Preserve the unbound
        # action as a standalone asset so it can be selected in the editor later.
        Write-Warning "The action '$($action.name)' will have no runtime value until mapped."
    }
    $name = 'IA_Legacy_{0:D2}.inputaction' -f $actionIds.Count
    $modifiers = @()
    if ($type -ne 0) {
        # ID 4 is the existing magnitude clamp with a fixed upper bound of 1.
        $modifiers = @(@{ kind = 4; value = @(1, 1) })
    }
    $documents.Add($name, @{
        version = 1
        name = $action.name
        type = $type
        consumeInput = $false
        modifiers = $modifiers
        trigger = @{ kind = 0; threshold = $threshold; seconds = 0.5; chord = '' }
    })
    foreach ($binding in $action.bindings) {
        Assert-BindingInteger $binding.source 10 'source'
        Assert-BindingInteger $binding.code ([uint32]::MaxValue) 'code'
        Assert-BindingInteger $binding.slot 3 'slot'
        if (($binding.source -eq 0 -and $binding.code -gt 255) -or
            ($binding.source -eq 1 -and ($binding.code -eq 0 -or ($binding.code -gt 0xF3FF -or ($binding.code -band 0x0C00)) -or
                ($binding.code -band ($binding.code - 1)))) -or $binding.scale -isnot [array] -or $binding.scale.Count -ne 2) {
            throw "Invalid binding for $($action.name)."
        }
        $scale = @($binding.scale | ForEach-Object {
            $axis = [double]$_
            if ($null -eq $_ -or [double]::IsNaN($axis) -or [Math]::Abs($axis) -gt 100) {
                throw "Invalid scale for $($action.name)."
            }
            $axis
        })
        if ($type -ne 2) {
            # The legacy evaluator discarded Y before applying the magnitude clamp.
            $scale[1] = 0
        }
        $groups[$context].Add(@{
            action = "Input/$name"
            source = $binding.source
            code = $binding.code
            slot = $binding.slot
            scale = $scale
            modifiers = @()
        })
    }
}

$references = [System.Collections.Generic.List[object]]::new()
foreach ($context in $groups.Keys) {
    if ($groups[$context].Count -gt 256) {
        throw "Context '$context' exceeds the 256-mapping limit."
    }
    $name = 'IMC_Legacy_{0:D2}.inputcontext' -f ($references.Count + 1)
    $documents.Add($name, @{ version = 1; name = $context; mappings = $groups[$context].ToArray() })
    $references.Add(@{
        asset = "Input/$name"
        priority = if ($context -ceq $common) { -1 } else { 0 }
        active = $context -ceq 'Gameplay' -or $context -ceq $common
    })
}

# Build the complete plan before touching disk, and publish settings last.
$staging = New-Item -ItemType Directory -Path $Destination -ErrorAction Stop
$assets = New-Item -ItemType Directory -Path (Join-Path $staging.FullName 'Assets/Input') -Force
$config = New-Item -ItemType Directory -Path (Join-Path $staging.FullName 'Config')
foreach ($name in $documents.Keys) {
    Write-InputJson (Join-Path $assets.FullName $name) $documents[$name]
}
Write-InputJson (Join-Path $config.FullName 'Input.settings') @{ version = 2; contexts = $references.ToArray() }
$staging.FullName
