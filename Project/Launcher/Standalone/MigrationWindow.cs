using System.IO;
using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;

namespace NexusLauncher;

internal sealed class MigrationWindow : Window
{
    readonly ProjectEntry project;
    readonly string tool, registry;
    readonly ListBox targets = new() { MinHeight = 96, MaxHeight = 155 };
    readonly TextBox review = new() { IsReadOnly = true, TextWrapping = TextWrapping.Wrap, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
    readonly TextBlock status = new() { TextWrapping = TextWrapping.Wrap, Margin = new(0, 8, 0, 0) };
    readonly CheckBox acknowledge = new() { Content = "エディタを閉じました。変更後に再ビルドと動作確認を行います。", Margin = new(0, 10, 0, 10) };
    readonly Button inspect = new() { Content = "互換性を確認" }, apply = new() { Content = "確認した変更を適用" }, restore = new() { Content = "復旧ファイルから元に戻す…" };
    readonly Button cancelReview = new() { Content = "確認をキャンセル", Visibility = Visibility.Collapsed };
    CancellationTokenSource? reviewCancellation;
    string? plan;
    bool busy;

    public MigrationWindow(Window owner, ProjectEntry project, IEnumerable<Installed> engines, string tool, string registry, string? preferred)
    {
        Owner = owner;
        this.project = project;
        this.tool = tool;
        this.registry = registry;
        Resources.MergedDictionaries.Add(owner.Resources);
        Background = owner.Background;
        Foreground = owner.Foreground;
        FontFamily = owner.FontFamily;
        FontSize = owner.FontSize;
        Title = $"エンジンの変更 — {project.Name}";
        Width = 840; Height = 650; MinWidth = 550; MinHeight = 490;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        acknowledge.Foreground = Foreground;
        var layout = new DockPanel { Margin = new(22) };
        var header = new StackPanel();
        header.Children.Add(new TextBlock { Text = $"現在のエンジン: {project.EngineId} {project.Version} ({project.Association})", FontSize = 19, Margin = new(0, 0, 0, 10), TextWrapping = TextWrapping.Wrap });
        header.Children.Add(new TextBlock { Text = "移行先のエンジン", Margin = new(0, 0, 0, 6) });
        header.Children.Add(targets);
        header.Children.Add(inspect);
        header.Children.Add(cancelReview);
        cancelReview.Click += (_, _) => reviewCancellation?.Cancel();
        DockPanel.SetDock(header, Dock.Top);
        layout.Children.Add(header);
        var footer = new StackPanel();
        footer.Children.Add(acknowledge);
        var buttons = new WrapPanel();
        buttons.Children.Add(apply); buttons.Children.Add(restore);
        footer.Children.Add(buttons); footer.Children.Add(status);
        DockPanel.SetDock(footer, Dock.Bottom);
        layout.Children.Add(footer);
        layout.Children.Add(review);
        Content = layout;

        targets.ItemsSource = engines.Where(engine => File.Exists(engine.Manifest)
            && (engine.Id != project.EngineId || engine.Version != project.Version || engine.Association != project.Association))
            .OrderByDescending(engine => Version.TryParse(engine.Version, out var number) ? number : null).ToArray();
        targets.SelectionChanged += (_, _) => Invalidate();
        acknowledge.Checked += (_, _) => UpdateActions();
        acknowledge.Unchecked += (_, _) => UpdateActions();
        inspect.Click += async (_, _) => await Run(Prepare);
        apply.Click += async (_, _) => await Run(Apply);
        restore.Click += async (_, _) =>
        {
            var picker = new OpenFileDialog { Filter = "移行の復旧記録 (Recovery.json)|Recovery.json", InitialDirectory = Path.GetDirectoryName(project.File) };
            if (picker.ShowDialog(this) != true || MessageBox.Show(this, "エディタを閉じた状態で、元のエンジン指定に戻しますか？",
                "エンジン指定を復旧", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes) return;
            await Run(async () =>
            {
                await Distribution.Run(tool, ["migration-restore", project.File, picker.FileName], CancellationToken.None);
                Invalidate();
                status.Text = "元のエンジン指定に復旧しました。";
                await Register();
            });
        };
        Closing += (_, e) => e.Cancel = busy;
        if (preferred is not null)
            targets.SelectedItem = targets.Items.Cast<Installed>().FirstOrDefault(engine => engine.Id == project.EngineId && engine.Version == preferred &&
                engine.Association == "installed" && engine.Configuration == project.Configuration);
        Invalidate();
    }

    void Invalidate()
    {
        plan = null;
        review.Clear();
        acknowledge.IsChecked = false;
        status.Text = targets.Items.Count == 0 ? "移行できる別のエンジンをインストールしてください。" : "移行先を選んで互換性を確認してください。";
        UpdateActions();
    }
    void UpdateActions()
    {
        targets.IsEnabled = restore.IsEnabled = !busy;
        inspect.IsEnabled = !busy && targets.SelectedItem is Installed;
        acknowledge.IsEnabled = !busy && plan is not null;
        apply.IsEnabled = acknowledge.IsEnabled && acknowledge.IsChecked == true;
    }
    async Task Prepare()
    {
        Invalidate();
        status.Text = "互換性を確認しています…";
        var engine = (Installed)targets.SelectedItem;
        var folder = Path.Combine(Distribution.DataRoot, "MigrationReviews", Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(folder);
        string file = Path.Combine(folder, "Review.json");
        using var cancellation = new CancellationTokenSource();
        reviewCancellation = cancellation;
        cancelReview.Visibility = Visibility.Visible;
        status.Text = "SDKとレベルの互換性を確認しています…";
        string result;
        try
        {
            // 確認は読み取り専用。大きなSDKの照合中でも中断して移行先を選び直せる。
            result = await Distribution.Run(tool, ["migration-plan", project.File, engine.Manifest, file], cancellation.Token);
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested)
        {
            status.Text = "互換性の確認をキャンセルしました。";
            return;
        }
        finally
        {
            reviewCancellation = null;
            cancelReview.Visibility = Visibility.Collapsed;
        }
        if (!File.Exists(file)) throw new IOException("移行計画が作成されませんでした。");
        review.Text = $"変更前: {project.EngineId} {project.Version} ({project.Association})\n変更後: {engine.Id} {engine.Version} ({engine.Association})\n\n" +
            "エンジン指定を更新します。ゲーム固有コードやAssetの互換性は再ビルド後に確認してください。元の設定と復旧記録は適用時に保存されます。\n\n" + result;
        plan = file;
        status.Text = "内容を確認してから適用してください。";
    }
    async Task Apply()
    {
        var file = plan ?? throw new IOException("互換性を再確認してください。");
        plan = null;
        var result = await Distribution.Run(tool, ["migration-apply", file, "--accept-api-risk"], CancellationToken.None);
        review.AppendText("\n\n" + result);
        status.Text = "エンジン指定を変更しました。エディタを開いて再ビルドしてください。";
        await Register();
    }
    async Task Register()
    {
        try { await Distribution.Run(tool, ["register", project.File, registry], CancellationToken.None); }
        catch (Exception ex) { status.Text += " 一覧の更新に失敗しました。 " + ex.Message; }
    }
    async Task Run(Func<Task> action)
    {
        if (busy) return;
        busy = true;
        UpdateActions();
        try { await action(); }
        catch (Exception ex)
        {
            plan = null;
            status.Text = "エンジン変更の処理に失敗しました。";
            review.AppendText($"\n{ex.Message.Trim()}");
        }
        finally { busy = false; UpdateActions(); }
    }
}
