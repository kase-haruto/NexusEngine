using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace NexusLauncher;

public partial class LauncherWindow
{
    void CreatePage(StackPanel panel)
    {
        var card = Card(panel, "テンプレートから作成");
        var engines = List(card, 105, "作成先のエンジン");
        engines.ItemsSource = installed.Where(engine => preview || File.Exists(engine.Manifest)).ToArray();
        card.Children.Add(Text("テンプレート"));
        var templates = List(card, double.NaN, "テンプレート");
        templates.MinHeight = 115;
        templates.MaxHeight = 245;
        templates.ItemsPanel = new ItemsPanelTemplate(new FrameworkElementFactory(typeof(WrapPanel)));
        ProjectTemplateDescriptor? SelectedTemplate() => (templates.SelectedItem as ListBoxItem)?.Tag as ProjectTemplateDescriptor;
        var detail = Text("エンジンを選択するとテンプレートが表示されます。");
        card.Children.Add(detail);
        var image = PreviewImage(null, 130);
        image.Visibility = Visibility.Collapsed;
        card.Children.Add(image);
        var name = Field(card, "プロジェクト名", "MyProject");
        var parent = Field(card, "保存先の親フォルダー", Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments));
        var create = Primary("プロジェクトを作成", async () =>
        {
            if (engines.SelectedItem is not Installed engine || SelectedTemplate() is not { } template) return;
            if (await Work(async token =>
            {
                EnsureTool();
                var file = await ProjectCreationService.Create(Tool, engine, template, parent.Text, name.Text, token);
                await Distribution.Run(Tool, ["register", file], token);
                Refresh();
                selectedProject = file;
                var created = projects.FirstOrDefault(p => string.Equals(p.File, file, StringComparison.OrdinalIgnoreCase));
                if (created is not null && ProjectPreviewMetadata.DefaultImage(created) is string thumbnail &&
                    LoadPreview(thumbnail) is not BitmapSource { PixelWidth: 640, PixelHeight: 360 })
                {
                    try
                    {
                        await Distribution.Run(Tool, ["open", file, EngineRegistry, engine.Configuration], token);
                        ProjectPreviewMetadata.RecordLaunch(created);
                        Refresh();
                    }
                    catch (Exception ex) when (ex is not OperationCanceledException)
                    {
                        throw new IOException($"プロジェクトは作成されました。エディタの初回起動に失敗しました。\n{ex.Message}", ex);
                    }
                }
            }, "プロジェクトを作成しています…")) ShowPage(0);
        });
        var enlarge = Action("プレビューを拡大", () => OpenPreview("テンプレート", image.Source));
        card.Children.Add(Row(Action("保存先を選択", () => Browse(parent)), enlarge, create));
        create.IsEnabled = enlarge.IsEnabled = false;
        int revision = 0;
        templates.SelectionChanged += (_, _) =>
        {
            var item = SelectedTemplate();
            detail.Text = item is null ? "テンプレートを選択してください。" : string.IsNullOrEmpty(item.Error) ? item.Description : item.Error;
            if (item is not null && !string.IsNullOrWhiteSpace(item.InitialLevel)) detail.Text += $"\n開始レベル: {item.InitialLevel}";
            image.Source = item is not null && PreviewImages.Supports(item) ? LoadPreview(item.PreviewImage) : null;
            image.Visibility = image.Source is null ? Visibility.Collapsed : Visibility.Visible;
            enlarge.IsEnabled = image.Source is not null;
            create.IsEnabled = item?.CanCreate == true && !preview;
        };
        engines.SelectionChanged += async (_, _) =>
        {
            int request = ++revision;
            templates.Items.Clear();
            create.IsEnabled = false;
            if (engines.SelectedItem is not Installed engine) return;
            detail.Text = "テンプレートを読み込んでいます…";
            try
            {
                var items = preview ? new[] { new ProjectTemplateDescriptor("blank", "Empty", "空のレベルから開始します。",
                    "image", Path.Combine(ProjectCreationService.TemplatesRoot, "Blank", "Preview.png"), "Startup", ""),
                    new ProjectTemplateDescriptor("basic-3d", "Basic Level", "カメラと平行光源を配置します。",
                    "image", Path.Combine(ProjectCreationService.TemplatesRoot, "Basic3D", "Preview.png"), "Startup", "") }
                    : await ProjectCreationService.Templates(Tool, engine, lifetime.Token);
                if (activePage != 2 || request != revision) return;
                foreach (var template in items)
                {
                    var tile = new StackPanel { Width = 150 };
                    var thumbnail = PreviewImages.Supports(template) ? LoadPreview(template.PreviewImage) : null;
                    tile.Children.Add(PreviewImage(thumbnail, 75));
                    tile.Children.Add(new TextBlock { Text = template.Name, TextWrapping = TextWrapping.Wrap, FontWeight = FontWeights.SemiBold });
                    var item = new ListBoxItem { Tag = template, Content = tile, ToolTip = template.CanCreate ? template.Description : template.Error };
                    System.Windows.Automation.AutomationProperties.SetName(item, template.Name);
                    templates.Items.Add(item);
                }
                if (items.Length > 0) templates.SelectedIndex = 0;
                else detail.Text = "対応テンプレートがありません。";
            }
            catch (Exception ex) when (ex is not OperationCanceledException)
            {
                if (activePage == 2 && request == revision) detail.Text = ex.Message;
            }
            catch (OperationCanceledException) { }
        };
        if (engines.Items.Count > 0)
        {
            var preferred = engines.Items.Cast<Installed>().FirstOrDefault(engine =>
                string.Equals(engine.Manifest, defaultEngineManifest, StringComparison.OrdinalIgnoreCase));
            if (preferred is not null) engines.SelectedItem = preferred;
            else engines.SelectedIndex = 0;
        }
        else detail.Text = "先にエンジンをインストールまたは登録してください。";
    }

    void GitPage(StackPanel panel)
    {
        var card = Card(panel, "リポジトリをクローン");
        var url = Field(card, "GitリポジトリURL (HTTPS)");
        var parent = Field(card, "保存先の親フォルダー", Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments));
        var name = Field(card, "新しいフォルダー名");
        card.Children.Add(Text("非公開リポジトリはGit Credential Managerで認証してください。クローン後に登録する .nxproject を選べます。"));
        card.Children.Add(Row(Action("保存先を選択", () => Browse(parent)), Primary("クローンして追加", async () =>
        {
            string? destination = null;
            if (!await Work(async token =>
            {
                EnsureTool();
                var source = Distribution.Https(url.Text.Trim());
                destination = ProjectCreationService.Target(parent.Text, name.Text);
                await Distribution.Run("git", ["-c", "credential.interactive=false", "clone", "--", source.AbsoluteUri, destination], token);
            }, "Gitリポジトリを取得しています…")) return;
            var file = ChooseFile(this, "Nexus project|*.nxproject", destination);
            if (file is not null) await RegisterProject(file);
            else StatusText.Text = $"クローン済み: {destination}";
        })));
    }

    void LauncherPage(StackPanel panel)
    {
        if (!preview && launcherAccount.Account?.IsDeveloper == true) AddEngineReleaseCard(panel);
        var card = Card(panel, "ランチャーの更新");
        card.Children.Add(Text($"使用中のバージョン: {settings.LauncherVersion}"));
        var list = List(card, 145, "ランチャーの配布バージョン");
        list.ItemsSource = launcherReleases;
        var notes = Field(card, "リリースノート", readOnly: true);
        notes.Height = 90;
        notes.VerticalScrollBarVisibility = ScrollBarVisibility.Auto;
        var install = Primary("選択したバージョンをインストール", async () =>
        {
            if (list.SelectedItem is Release release && Confirm("ランチャーを更新", $"Launcher {release.Version} をインストールしますか？"))
                await UpdateLauncher(release);
        });
        list.SelectionChanged += (_, _) =>
        {
            notes.Text = (list.SelectedItem as Release)?.Changes ?? "";
            install.IsEnabled = list.SelectedItem is Release;
        };
        install.IsEnabled = false;
        if (launcherReleases.Length > 0) list.SelectedIndex = 0;
        card.Children.Add(Row(Action("更新一覧を取得", async () =>
        {
            if (await Work(async token => launcherReleases = await ReadLauncherCatalog(token), "ランチャーの更新一覧を取得しています…")) ShowPage(5);
        }), install));
        var maintenance = Card(panel, "ランチャーの配置");
        maintenance.Children.Add(Text(AppContext.BaseDirectory));
        maintenance.Children.Add(Action("ランチャーをアンインストール", async () =>
        {
            if (!LauncherInstallation.CanUninstall(AppContext.BaseDirectory))
            {
                MessageBox.Show(this, "セットアップでインストールしたランチャーだけを削除できます。"); return;
            }
            if (!Confirm("ランチャーの削除", "このランチャーを削除しますか？エンジンとプロジェクトは保持します。")) return;
            await Work(async token =>
            {
                await Task.Run(() => LauncherInstallation.StartUninstall(AppContext.BaseDirectory), token);
                exitRequested = true;
            }, "アンインストールを準備しています…");
        }));
    }

    readonly LauncherAccountSession launcherAccount = new();

    void AccountPage(Panel panel)
    {
        var card = Card(panel, "");
        if (launcherAccount.Account is { } account)
        {
            card.Children.Add(Text(account.Email));
            card.Children.Add(Text(account.IsDeveloper ? "開発者" : "一般ユーザー"));
            card.Children.Add(Row(Action("ログアウト", () =>
            {
                accountExpiry.Stop();
                launcherAccount.SignOut();
                ShowPage(6);
            })));
            return;
        }
        card.Children.Add(Text("ブラウザーでメール認証を完了すると、ランチャーにログインします。"));
        var signIn = Primary("メールでログイン", async () =>
        {
            if (await Work(SignInAsync, "ブラウザーでメール認証を完了してください…"))
            {
                accountExpiry.Start();
                ShowPage(6);
            }
        });
        signIn.IsEnabled = !preview;
        card.Children.Add(signIn);
    }

    async Task SignInAsync(CancellationToken token)
    {
        using var callback = new AccountCallback();
        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(token);
        deadline.CancelAfter(TimeSpan.FromMinutes(5));
        var address = launcherAccount.BeginSignIn(callback.Port, callback.State);
        using var browser = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(address.AbsoluteUri) { UseShellExecute = true });
        try
        {
            var code = await callback.WaitAsync(deadline.Token);
            await launcherAccount.SignInAsync(code, deadline.Token);
        }
        catch (OperationCanceledException) when (!token.IsCancellationRequested)
        {
            throw new TimeoutException("ログインがタイムアウトしました。もう一度メールでログインしてください。");
        }
    }

    void AddEngineReleaseCard(Panel panel)
    {
        string? ResolveSource()
        {
            var legacyPath = Path.Combine(Distribution.DataRoot, "release-source.txt");
            var previousSource = File.Exists(legacyPath) ? File.ReadAllText(legacyPath).Trim() : null;
            return EngineReleaseProcess.SelectSource(installed, defaultEngineManifest, AppContext.BaseDirectory, previousSource);
        }
        var publishing = Card(panel, "エンジンの配布");
        string? source;
        try { source = ResolveSource(); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            publishing.Children.Add(Text(ex.Message));
            return;
        }
        if (source is null)
        {
            publishing.Children.Add(Text("配布元を特定できません。インストール済み画面で配布に使う開発用エンジンを登録してください。複数ある場合は使用する開発用エンジンを既定にしてください。"));
            return;
        }
        publishing.Children.Add(Text($"配布元　{source}"));
        publishing.Children.Add(Primary("エンジンの配布を開く", async () =>
        {
            if (!await Work(async token =>
            {
                await launcherAccount.RequireDeveloperAsync(token);
                Refresh();
                if (!string.Equals(source, ResolveSource(), StringComparison.OrdinalIgnoreCase))
                    throw new InvalidOperationException("配布元が変わりました。表示されたソースを確認してください。");
            }, "開発者権限と配布元を確認しています…"))
            {
                ShowPage(5);
                return;
            }
            new EngineReleaseWindow(source, launcherAccount) { Owner = this }.ShowDialog();
            ShowPage(5);
        }));
    }

    async Task<Release[]> ReadLauncherCatalog(CancellationToken token) =>
        (await Distribution.LoadCatalog(LauncherUpdates.CatalogUrl(settings), token))
            .Where(item => item.Id == "nexus-launcher" && item.Configuration == "Release").ToArray();

    async Task UpdateLauncher(Release release) => await Work(async token =>
    {
        var progress = new Progress<int>(value => SetProgress($"Launcher {release.Version} を取得中  {value}%", value));
        var installer = await LauncherUpdates.Download(release, Path.Combine(Distribution.DataRoot, "Updates"), progress, token);
        token.ThrowIfCancellationRequested();
        LauncherUpdates.StartInstaller(installer);
        exitRequested = true;
    }, "新しいランチャーをダウンロードしています…");

    static Version? StableVersion(string? value) => Version.TryParse(value, out var version) && version.Build >= 0 && version.Revision < 0 ? version : null;
    static Release? Latest(IEnumerable<Release> releases, string id, string configuration) => releases
        .Where(item => item.Id == id && item.Configuration == configuration && StableVersion(item.Version) is not null)
        .OrderByDescending(item => StableVersion(item.Version)).FirstOrDefault();
    static bool Newer(string candidate, string? current) =>
        StableVersion(candidate) is { } next && StableVersion(current) is { } existing && next > existing;

    async Task CheckUpdates()
    {
        async Task<Release[]?> TryFetch(Func<CancellationToken, Task<Release[]>> fetch)
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(12));
            try { return await fetch(timeout.Token); }
            catch (Exception ex) when (ex is IOException or InvalidDataException or HttpRequestException or JsonException
                or OperationCanceledException or ArgumentException or FormatException or InvalidOperationException) { return null; }
        }
        var previousEngineReleases = engineReleases;
        var previousLauncherReleases = launcherReleases;
        var launcherCheck = TryFetch(ReadLauncherCatalog);
        var engineCheck = TryFetch(token => !string.IsNullOrWhiteSpace(settings.CatalogFile)
            ? Distribution.LoadLocalCatalog(settings.CatalogFile, token)
            : Distribution.LoadCatalog(engineCatalog, token));
        await Task.WhenAll(launcherCheck, engineCheck);
        try
        {
            while (operation is not null || !IsActive)
                await Task.Delay(250, lifetime.Token);
        }
        catch (OperationCanceledException) { return; }
        if (lifetime.IsCancellationRequested) return;
        if (ReferenceEquals(previousLauncherReleases, launcherReleases))
            launcherReleases = launcherCheck.Result ?? launcherReleases;
        if (ReferenceEquals(previousEngineReleases, engineReleases) && engineCheck.Result is { } releases)
        {
            engineReleases = releases;
            if (!string.IsNullOrWhiteSpace(settings.CatalogFile))
                localCatalogRoot = Path.GetDirectoryName(Path.GetFullPath(settings.CatalogFile));
        }
        if (activePage is 1 or 5) ShowPage(activePage);
        var launcher = Latest(launcherReleases, "nexus-launcher", "Release");
        if (launcher is not null && Newer(launcher.Version, settings.LauncherVersion) &&
            Confirm("ランチャーの更新", $"Launcher {settings.LauncherVersion} → {launcher.Version}\n新しいバージョンをインストールしますか？", "更新をインストール"))
        {
            await UpdateLauncher(launcher);
            if (exitRequested || lifetime.IsCancellationRequested) return;
        }
        var group = installed.Where(item => item.Association == "installed" && File.Exists(item.Manifest) &&
            item.Id == "nexus" && item.Configuration == "Release" && StableVersion(item.Version) is not null);
        var current = group.OrderByDescending(item => StableVersion(item.Version)).FirstOrDefault();
        var latest = Latest(engineReleases, "nexus", "Release");
        if (current is not null && latest is not null && Newer(latest.Version, current.Version) &&
            Confirm("エンジンの更新", $"NexusEngine {current.Version} → {latest.Version}\n新しいバージョンを追加でインストールしますか？\n既存プロジェクトのエンジン指定は、移行画面で確認できます。", "追加インストール"))
            await InstallEngine(latest, engineFolder);
    }

    async Task<bool> OfferProjectUpdate(ProjectEntry project)
    {
        var latest = Latest(engineReleases, project.EngineId, project.Configuration);
        if (project.Association != "installed" || latest is null || !Newer(latest.Version, project.ResolvedEngineVersion ?? project.Version) ||
            !promptedProjects.Add(project.File)) return false;
        var alreadyInstalled = installed.Any(item => item.Association == "installed" && item.Id == latest.Id &&
            item.Version == latest.Version && item.Configuration == latest.Configuration && File.Exists(item.Manifest));
        if (!Confirm("プロジェクトのエンジン更新", $"「{project.Name}」は旧バージョンを使用しています。\nNexusEngine {latest.Version} への移行を確認しますか？", "移行を確認")) return false;
        if (!alreadyInstalled && !await InstallEngine(latest, engineFolder)) return true;
        OpenMigration(project, latest.Version);
        return true;
    }

    void OpenMigration(ProjectEntry project, string? version = null)
    {
        try
        {
            EnsureTool();
            var dialog = new MigrationWindow(this, project, installed, Tool, ProjectRegistry, version);
            dialog.ShowDialog();
            Refresh();
            ShowPage(0);
        }
        catch (Exception ex) { Error(ex); }
    }
}
