[CmdletBinding()]
param([switch]$ValidateOnly, [switch]$SuggestOnly)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Release-Common.ps1')
$repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../..'))
$policy = Read-ReleaseJson (Join-Path $repository 'release-policy.json')
$catalogPath = Join-Path $repository $policy.paths.localCatalog
$catalog = if (Test-Path -LiteralPath $catalogPath) { Read-ReleaseJson $catalogPath } else { [pscustomobject]@{schemaVersion=1;releases=@()} }
$publicWarning = ''
try {
    $origin = $policy.hosting.siteOrigin.TrimEnd('/')
    $public = Invoke-RestMethod -Uri "$origin/releases.json" -TimeoutSec 10
    if ($public.schemaVersion -ne 1 -or -not $public.releases) { throw 'Invalid public catalog.' }
    foreach ($entry in $public.releases) { Assert-PublicRelease $entry $policy.distribution.repository }
    $catalog = [pscustomobject]@{schemaVersion=1;releases=@($catalog.releases) + @($public.releases | Where-Object { $_.version -notin $catalog.releases.version })}
} catch {
    $publicWarning = ' 公開一覧を取得できませんでした。番号の初期値はローカル一覧に基づきます。'
}
$next = Get-NextReleaseVersion $catalog
if ($SuggestOnly) {
    @{ version=$next; publicCatalogAvailable=($publicWarning -eq '') } | ConvertTo-Json -Compress
    return
}
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[Windows.Forms.Application]::EnableVisualStyles()
$form = New-Object Windows.Forms.Form
$form.Text = 'NexusEngine 新版の配布'
$form.ClientSize = New-Object Drawing.Size(700, 580)
$form.StartPosition = 'CenterScreen'
$form.MinimumSize = $form.Size
$form.Font = New-Object Drawing.Font('Yu Gothic UI', 10)
$label = New-Object Windows.Forms.Label
$label.Text = 'バージョン（初期値は最新版の次のpatch。新機能はminor、互換性破壊はmajorへ変更）'
$label.SetBounds(20, 15, 660, 45)
$form.Controls.Add($label)
$versionBox = New-Object Windows.Forms.TextBox
$versionBox.SetBounds(20, 60, 200, 30)
$form.Controls.Add($versionBox)
$notesLabel = New-Object Windows.Forms.Label
$notesLabel.Text = '変更点・互換性・既知の問題（Markdown。リリースノートとして公開されます）'
$notesLabel.SetBounds(20, 105, 660, 25)
$form.Controls.Add($notesLabel)
$notesBox = New-Object Windows.Forms.TextBox
$notesBox.Multiline = $true
$notesBox.AcceptsReturn = $true
$notesBox.ScrollBars = 'Vertical'
$notesBox.SetBounds(20, 135, 660, 290)
$notesBox.Anchor = 'Top, Bottom, Left, Right'
$form.Controls.Add($notesBox)
$localOnly = New-Object Windows.Forms.CheckBox
$localOnly.Text = 'ローカルのビルド・検証・ZIP生成まで（公開しない）'
$localOnly.SetBounds(20, 440, 660, 30)
$localOnly.Anchor = 'Bottom, Left'
$form.Controls.Add($localOnly)
$status = New-Object Windows.Forms.Label
$status.Text = '公開先: GitHub Releases / Cloudflare無料サイト。既存ランチャーを再利用します。' + $publicWarning
$status.SetBounds(20, 475, 660, 40)
$status.Anchor = 'Bottom, Left, Right'
$form.Controls.Add($status)
$button = New-Object Windows.Forms.Button
$button.Text = 'ビルド・検証して公開'
$button.SetBounds(430, 525, 250, 38)
$button.Anchor = 'Bottom, Right'
$form.Controls.Add($button)
$localOnly.Add_CheckedChanged({
    $button.Text = if ($localOnly.Checked) { 'ビルド・検証してZIPを作成' } else { 'ビルド・検証して公開' }
})
$versionBox.Add_TextChanged({
    if ($versionBox.Text -match '^\d+\.\d+\.\d+$') {
        $existing = Join-Path $repository ($policy.paths.releaseNotesPattern.Replace('<version>', $versionBox.Text))
        if (Test-Path -LiteralPath $existing) { $notesBox.Text = [IO.File]::ReadAllText($existing) }
    }
})
$versionBox.Text = $next
$runner = Join-Path $PSScriptRoot 'Publish-EngineRelease.ps1'
$shell = (Get-Process -Id $PID).Path
$button.Add_Click({
    try {
        Assert-ReleaseVersion $versionBox.Text
        if ([string]::IsNullOrWhiteSpace($notesBox.Text)) { throw '変更点を入力してください。' }
        $null = Merge-ReleaseCatalog $catalog ([pscustomobject]@{id=$policy.platform.engineId;version=$versionBox.Text;configuration='Release'})
        if (Test-Path -LiteralPath (Join-Path $repository "$($policy.paths.releaseRoot)/v$($versionBox.Text)")) { throw '同じ版の出力先が存在します。前回の結果を確認するか、別の版を指定してください。' }
        $inputRoot = Join-Path $repository 'Generated/ReleaseWork/Inputs'
        [IO.Directory]::CreateDirectory($inputRoot) | Out-Null
        $changes = Join-Path $inputRoot ([guid]::NewGuid().ToString('N') + '.md')
        [IO.File]::WriteAllText($changes, $notesBox.Text, [Text.UTF8Encoding]::new($false))
        # Encode the command so spaces, Japanese text, and quoting never become shell syntax.
        $quote = { param($value) "'" + $value.Replace("'", "''") + "'" }
        $command = "try { & $(& $quote $runner) -Version $(& $quote $versionBox.Text) -ChangesFile $(& $quote $changes)"
        $command += ' -UpdateDraftNotes'
        if ($localOnly.Checked) { $command += ' -PrepareOnly' }
        $command += "; Write-Host '処理が完了しました。' -ForegroundColor Green } catch { Write-Host (`$_ | Out-String) -ForegroundColor Red }; Read-Host 'Enterで閉じる'"
        $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
        # This visible console is the user's interactive progress/result window.
        $process = Start-Process -FilePath $shell -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-EncodedCommand',$encoded) -PassThru
        $button.Enabled = $false
        $versionBox.Enabled = $false
        $notesBox.ReadOnly = $true
        $localOnly.Enabled = $false
        $status.Text = '処理を開始しました。別ウィンドウに進捗・ログの場所・成功または失敗が表示されます。'
        $form.Tag = $process
    } catch {
        [Windows.Forms.MessageBox]::Show($_.Exception.Message, '開始できません', 'OK', 'Error') | Out-Null
    }
})
if ($ValidateOnly) {
    Write-Output "Release form OK: $($form.Controls.Count) controls, suggested version $next"
    $form.Dispose()
    return
}
try { $null = $form.ShowDialog() } finally { $form.Dispose() }
