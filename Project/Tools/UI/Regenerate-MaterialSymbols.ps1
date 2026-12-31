#requires -Version 7.0
# Offline deterministic regeneration of the pinned Material Symbols assets.
# Default mode verifies source and PNG hashes; -UpdateManifest writes the PNGs
# and updates their recorded raster hashes after intentional source changes.
param([switch]$UpdateManifest)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore,WindowsBase
$root = (Resolve-Path (Join-Path $PSScriptRoot '../../Resources/Editor/Icons')).Path
$manifestPath = Join-Path $root 'IconSources.json'
$manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
$commit = '10ecc14790612ca8fd164e3f4ffe9c16fc50d5b7'
foreach ($icon in $manifest) {
    if (-not $icon.sourceFile) { continue }
    $symbol = [string]$icon.symbol
    if ($symbol -cnotmatch '^[a-z0-9_]+$' -or $icon.target -cnotmatch '^[A-Za-z0-9_.-]+\.png$') { throw 'Invalid icon manifest name.' }
    $name = 'MaterialSymbolsSource/' + $symbol + '_24px.svg'
    $url = "https://raw.githubusercontent.com/google/material-design-icons/$commit/symbols/web/$symbol/materialsymbolsoutlined/${symbol}_24px.svg"
    if ($icon.sourceFile -cne $name -or $icon.source -cne $url -or $icon.sourceCommit -cne $commit -or $icon.license -cne 'Apache-2.0') { throw "Unexpected source for $symbol" }
    $source = Join-Path $root $name
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ine $icon.sourceSvgSha256) { throw "Source SHA mismatch: $symbol" }
    [xml]$svg = Get-Content -LiteralPath $source -Raw -Encoding UTF8
    if ($svg.svg.viewBox -ne '0 -960 960 960' -or $svg.svg.path.Count -ne 1 -or -not $svg.svg.path.d) { throw "Unsupported source geometry: $symbol" }
    $geometry = [Windows.Media.PathGeometry]::CreateFromGeometry([Windows.Media.Geometry]::Parse([string]$svg.svg.path.d))
    $geometry.FillRule = [Windows.Media.FillRule]::Nonzero
    $large = $icon.variants -contains 256
    if (($large -and ($icon.width -ne 336 -or $icon.height -ne 260)) -or (-not $large -and ($icon.width -ne 76 -or $icon.height -ne 104))) { throw "Unsupported icon size: $symbol" }
    $visual = [Windows.Media.DrawingVisual]::new()
    $dc = $visual.RenderOpen()
    $tiers = @(@{side=24; x=2; y=2}, @{side=72; x=2; y=30})
    if ($large) { $tiers += @{side=256; x=78; y=2} }
    foreach ($tier in $tiers) {
        $scale = $tier.side / 960.0
        $matrix = [Windows.Media.Matrix]::new($scale,0,0,$scale,$tier.x,($tier.y + $tier.side))
        $dc.PushTransform([Windows.Media.MatrixTransform]::new($matrix))
        $dc.DrawGeometry([Windows.Media.Brushes]::White,$null,$geometry)
        $dc.Pop()
    }
    $dc.Close()
    $bitmap = [Windows.Media.Imaging.RenderTargetBitmap]::new([int]$icon.width,[int]$icon.height,96,96,[Windows.Media.PixelFormats]::Pbgra32)
    $bitmap.Render($visual)
    $stride = [int]$icon.width * 4
    $pixels = [byte[]]::new($stride * [int]$icon.height)
    $bitmap.CopyPixels($pixels,$stride,0)
    $counts = @(0) * $tiers.Count
    for ($y=0; $y -lt $icon.height; ++$y) {
        for ($x=0; $x -lt $icon.width; ++$x) {
            $offset = $y * $stride + 4 * $x
            $alpha = $pixels[$offset+3]
            if ($alpha -eq 0) { continue }
            # Premultiplied BGRA must have equal B/G/R/alpha for white tint masks.
            if ($pixels[$offset] -ne $alpha -or $pixels[$offset+1] -ne $alpha -or $pixels[$offset+2] -ne $alpha) { throw "Non-white mask: $symbol" }
            $matched = $false
            for ($i=0; $i -lt $tiers.Count; ++$i) {
                $t = $tiers[$i]
                if ($x -ge $t.x -and $x -lt ($t.x+$t.side) -and $y -ge $t.y -and $y -lt ($t.y+$t.side)) {
                    $counts[$i]++; $matched = $true; break
                }
            }
            if (-not $matched) { throw "Pixel outside atlas tier: $symbol" }
        }
    }
    foreach ($n in $counts) { if ($n -eq 0) { throw "Empty atlas tier: $symbol" } }
    $encoder = [Windows.Media.Imaging.PngBitmapEncoder]::new()
    $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($bitmap))
    $stream = [IO.MemoryStream]::new()
    try { $encoder.Save($stream); $bytes = $stream.ToArray() } finally { $stream.Dispose() }
    $sha = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
    if ($UpdateManifest) {
        [IO.File]::WriteAllBytes((Join-Path $root $icon.target),$bytes)
        $icon.sha256 = $sha
    } elseif ($sha -ine $icon.sha256 -or (Get-FileHash -LiteralPath (Join-Path $root $icon.target) -Algorithm SHA256).Hash -ine $icon.sha256) {
        throw "Raster differs for $($icon.target). Review with -UpdateManifest."
    }
    Write-Output "$($icon.target) $sha"
}
if ($UpdateManifest) {
    $json = ($manifest | ConvertTo-Json -Depth 20)
    [IO.File]::WriteAllText($manifestPath,($json -replace "\r?\n", "`r`n") + "`r`n",[Text.UTF8Encoding]::new($false))
}
