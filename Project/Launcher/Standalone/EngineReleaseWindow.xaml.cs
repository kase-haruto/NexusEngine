using System.Diagnostics;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Threading;

namespace NexusLauncher;

internal partial class EngineReleaseWindow : Window
{
    const string VersionGuidance = "初期値は次の patch 版です。新機能は minor、互換性を破る変更は major に変更してください。";
    readonly string repository;
    readonly LauncherAccountSession developer;
    bool busy, closed;
    readonly CancellationTokenSource lifetime = new();
    CancellationTokenSource? current;

    void CancelClick(object sender, RoutedEventArgs e) => current?.Cancel();

    public EngineReleaseWindow(string repository, LauncherAccountSession developer)
    {
        this.repository = repository;
        this.developer = developer;
        InitializeComponent();
        SourcePath.Text = repository;
        VersionHint.Text = "公開一覧とローカル一覧から次のバージョンを確認しています…";
        Loaded += async (_, _) => await SuggestVersion();
        Closing += (_, e) => { e.Cancel = busy; current?.Cancel(); lifetime.Cancel(); };
        Closed += (_, _) => closed = true;
    }

    async Task SuggestVersion()
    {
        var output = new List<string>();
        try
        {
            int result = await EngineReleaseProcess.RunAsync(repository, "Start-EngineRelease.ps1",
                (line, error) =>
                {
                    if (!error) output.Add(line);
                }, lifetime.Token, "-SuggestOnly");
            if (closed) return;
            if (result != 0) throw new InvalidOperationException();
            using var suggestion = JsonDocument.Parse(string.Join(Environment.NewLine, output));
            if (string.IsNullOrWhiteSpace(ReleaseVersion.Text))
                ReleaseVersion.Text = suggestion.RootElement.GetProperty("version").GetString();
            VersionHint.Text = suggestion.RootElement.GetProperty("publicCatalogAvailable").GetBoolean()
                ? VersionGuidance
                : "公開一覧を取得できなかったため、初期値はローカル一覧に基づきます。 " + VersionGuidance;
        }
        catch (Exception)
        {
            if (!closed)
                VersionHint.Text = "次のバージョンを取得できませんでした。バージョンを入力してください。";
        }
    }

    async void CheckClick(object sender, RoutedEventArgs e) => await Run("-CheckOnly", "事前確認が完了しました。");
    async void PrepareClick(object sender, RoutedEventArgs e) => await Run("-PrepareOnly", "ローカルの SDK と ZIP を作成・検証しました。");
    async void PublishClick(object sender, RoutedEventArgs e) => await Run(null, "公開とダウンロード検証が完了しました。");

    async Task Run(string? mode, string success)
    {
        if (busy) return;
        var version = ReleaseVersion.Text.Trim();
        var notes = ReleaseNotes.Text;
        if (!Regex.IsMatch(version, @"\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\z") ||
            !Version.TryParse(version, out _))
        {
            RunStatus.Text = "バージョンを 2.1.0 の形式で入力してください。";
            ReleaseVersion.Focus();
            return;
        }
        if (string.IsNullOrWhiteSpace(notes))
        {
            RunStatus.Text = "リリースノートを入力してください。";
            ReleaseNotes.Focus();
            return;
        }
        if (mode is null && MessageBox.Show(this, $"NexusEngine {version} をビルド・検証し、GitHub Releases と公式サイトで公開しますか？",
                "エンジンの公開", MessageBoxButton.YesNo, MessageBoxImage.Question, MessageBoxResult.No) != MessageBoxResult.Yes)
            return;

        busy = true;
        using var operation = new CancellationTokenSource();
        current = operation;
        CancelRelease.IsEnabled = true;
        Actions.IsEnabled = ReleaseVersion.IsEnabled = UpdateDraft.IsEnabled = false;
        ReleaseNotes.IsReadOnly = true;
        OpenLog.IsEnabled = false;
        LogPath.Text = LogOutput.Text = "";
        RunStatus.Text = "開発者権限を確認しています…";
        RunProgress.Visibility = Visibility.Visible;
        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(300) };
        try
        {
            try
            {
                await developer.RequireDeveloperAsync(operation.Token);
            }
            catch (Exception ex)
            {
                RunStatus.Text = $"開発者権限を確認できませんでした。{ex.Message}";
                return;
            }
            var runDirectory = Directory.CreateDirectory(Path.Combine(repository, "Generated", "ReleaseWork", "Launcher",
                $"{version}-{Guid.NewGuid():N}"));
            var logPath = Path.Combine(runDirectory.FullName, "release.log");
            using var writer = new StreamWriter(new FileStream(logPath, FileMode.CreateNew, FileAccess.Write, FileShare.ReadWrite))
            {
                AutoFlush = true
            };
            var log = new EngineReleaseLog(writer);
            LogPath.Text = logPath;
            OpenLog.IsEnabled = true;
            log.Append($"NexusEngine {version} | {mode ?? "Publish"} | {DateTimeOffset.Now:yyyy-MM-dd HH:mm:ss zzz}");
            long lastRevision = -1;
            string RefreshLog()
            {
                var snapshot = log.Read(lastRevision);
                lastRevision = snapshot.Revision;
                if (snapshot.Tail is not null)
                {
                    LogOutput.Text = snapshot.Tail;
                    LogOutput.ScrollToEnd();
                }
                RunStatus.Text = $"実行中　{snapshot.Stage}";
                if (snapshot.WriteError is not null)
                    RunStatus.Text += $" ／ ログの保存に失敗しました（{snapshot.WriteError}）";
                return snapshot.Stage;
            }
            timer.Tick += (_, _) => RefreshLog();
            timer.Start();
            try
            {
                var changesFile = Path.Combine(runDirectory.FullName, "changes.md");
                await File.WriteAllTextAsync(changesFile, notes);
                var arguments = new List<string> { "-Version", version, "-ChangesFile", changesFile };
                if (mode is not null) arguments.Add(mode);
                if (UpdateDraft.IsChecked == true) arguments.Add("-UpdateDraftNotes");
                int result = await EngineReleaseProcess.RunAsync(repository, "Publish-EngineRelease.ps1", log.Append, operation.Token, [.. arguments]);
                log.Append($"PowerShell exit code: {result}");
                var stage = RefreshLog();
                RunStatus.Text = result == 0 ? success : $"失敗（終了コード {result}）　{stage}";
                if (log.Read(lastRevision).WriteError is { } error)
                    RunStatus.Text += $" ／ ログの保存に失敗しました（{error}）";
            }
            catch (Exception ex)
            {
                log.Append(ex.Message, error: true);
                RunStatus.Text = $"失敗　{RefreshLog()} ／ {ex.Message}";
            }
        }
        catch (Exception ex)
        {
            RunStatus.Text = $"配布ログの準備・保存に失敗しました。{ex.Message}";
        }
        finally
        {
            timer.Stop();
            current = null;
            CancelRelease.IsEnabled = false;
            busy = false;
            Actions.IsEnabled = ReleaseVersion.IsEnabled = UpdateDraft.IsEnabled = true;
            ReleaseNotes.IsReadOnly = false;
            RunProgress.Visibility = Visibility.Collapsed;
        }
    }

    void OpenLogClick(object sender, RoutedEventArgs e)
    {
        try { Process.Start(new ProcessStartInfo(LogPath.Text) { UseShellExecute = true }); }
        catch (Exception ex) { MessageBox.Show(this, ex.Message, "ログを開けませんでした"); }
    }
}
