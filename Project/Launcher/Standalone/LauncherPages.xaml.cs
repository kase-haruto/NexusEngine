using System.IO;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace NexusLauncher;

public partial class LauncherWindow
{
    void ProjectsPage(StackPanel panel)
    {
        panel.Children.Add(Row(Primary("＋ 新規プロジェクト", () => ShowPage(2)),
            Action("既存を追加", RegisterProject), Action("一覧を更新", () => { Refresh(); ShowPage(0); })));
        var layout = new Grid { Margin = new(0, 4, 0, 0) };
        layout.ColumnDefinitions.Add(new ColumnDefinition());
        layout.ColumnDefinitions.Add(new ColumnDefinition { Width = new(0) });
        layout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        layout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        var browseColumn = new StackPanel();
        var detailColumn = new StackPanel();
        Grid.SetRow(detailColumn, 1);
        layout.Children.Add(browseColumn);
        layout.Children.Add(detailColumn);
        panel.Children.Add(layout);
        layout.SizeChanged += (_, e) =>
        {
            if (!e.WidthChanged) return;
            bool wide = e.NewSize.Width >= 750;
            layout.ColumnDefinitions[1].Width = new(wide ? 300 : 0);
            browseColumn.Margin = new(0, 0, wide ? 12 : 0, 0);
            Grid.SetColumn(detailColumn, wide ? 1 : 0);
            Grid.SetRow(detailColumn, wide ? 0 : 1);
        };
        var browse = Card(browseColumn, "プロジェクト一覧");
        var query = Field(browse, "名前・保存場所で検索");
        var sort = new ComboBox { ItemsSource = new[] { "名前の昇順", "名前の降順", "エンジン順", "保存場所順" }, SelectedIndex = 0, MinWidth = 160 };
        browse.Children.Add(Row(sort));
        var list = List(browse, double.NaN, "プロジェクト一覧");
        list.MinHeight = 180;
        list.MaxHeight = 360;
        list.ItemsPanel = new ItemsPanelTemplate(new FrameworkElementFactory(typeof(WrapPanel)));
        var detail = Card(detailColumn, "プロジェクト詳細");
        var selectedImage = PreviewImage(null, 130);
        selectedImage.Visibility = Visibility.Collapsed;
        detail.Children.Add(selectedImage);
        var projectName = Text("", 18);
        var description = Text("", 13);
        description.Foreground = (Brush)FindResource("Text");
        detail.Children.Add(projectName);
        detail.Children.Add(description);
        var configuration = new ComboBox { ItemsSource = new[] { "Release", "Develop", "Debug" }, SelectedIndex = 0, MinWidth = 120 };
        ProjectEntry? Current() => (list.SelectedItem as ListBoxItem)?.Tag as ProjectEntry;
        async void Open(ProjectEntry? project)
        {
            if (project is null || (!preview && !File.Exists(project.File))) return;
            if (await OfferProjectUpdate(project)) return;
            string build = configuration.SelectedItem?.ToString() ?? "Release";
            if (await Work(async token =>
            {
                EnsureTool();
                await Distribution.Run(Tool, ["open", project.File, EngineRegistry, build], token);
                ProjectPreviewMetadata.RecordLaunch(project);
                Refresh();
            }, "エディタをビルドして起動しています…")) ShowPage(0);
        }
        void ShowInFolder(ProjectEntry project)
        {
            try
            {
                var folder = Path.GetDirectoryName(project.File)!;
                if (!Directory.Exists(folder)) throw new DirectoryNotFoundException(folder);
                using var explorer = Process.Start(new ProcessStartInfo(folder) { UseShellExecute = true });
            }
            catch (Exception ex) { Error(ex); }
        }
        var open = Primary("エディタで開く", () => Open(Current()));
        var migrate = Action("エンジンを変更", () => { if (Current() is { } project) OpenMigration(project); });
        var enlarge = Action("プレビューを拡大", () => { if (Current() is { } project) OpenPreview(project.Name, ProjectImage(project)); });
        var remove = Action("一覧から外す", () => { if (Current() is { } project) _ = RemoveProject(project, false); });
        var recycle = Action("ごみ箱へ移動", () => { if (Current() is { } project) _ = RemoveProject(project, true); });
        detail.Children.Add(Text("ビルド構成", 13));
        detail.Children.Add(Row(configuration, open));
        detail.Children.Add(Row(migrate, enlarge));
        detail.Children.Add(Row(remove, recycle));
        list.SelectionChanged += (_, _) =>
        {
            var project = Current();
            open.IsEnabled = migrate.IsEnabled = recycle.IsEnabled = project is not null && (preview || File.Exists(project.File));
            enlarge.IsEnabled = remove.IsEnabled = project is not null;
            selectedImage.Source = project is null ? null : ProjectImage(project);
            selectedImage.Visibility = selectedImage.Source is null ? Visibility.Collapsed : Visibility.Visible;
            projectName.Text = project?.Name ?? "";
            projectName.Visibility = project is null ? Visibility.Collapsed : Visibility.Visible;
            description.Text = project is null ? "プロジェクトを選択してください。" :
                $"{project.EngineId} {project.ResolvedEngineVersion ?? project.Version} ({project.Association})\n{project.File}";
            if (project is null) return;
            selectedProject = project.File;
            configuration.SelectedItem = project.Configuration;
        };
        list.MouseDoubleClick += (_, e) =>
        {
            if (e.ChangedButton == System.Windows.Input.MouseButton.Left && e.OriginalSource is DependencyObject source &&
                ItemsControl.ContainerFromElement(list, source) is ListBoxItem { Tag: ProjectEntry project }) Open(project);
        };
        var images = new List<(ProjectEntry Project, Image Image)>();
        refreshVisiblePreviews = () =>
        {
            foreach (var (project, image) in images)
            {
                var latest = ProjectImage(project);
                if (!ReferenceEquals(latest, image.Source)) image.Source = latest;
                if (ReferenceEquals(Current(), project)) selectedImage.Source = latest;
            }
        };
        void Reload()
        {
            IEnumerable<ProjectEntry> matches = projects.Where(p => p.Name.Contains(query.Text, StringComparison.OrdinalIgnoreCase)
                || p.File.Contains(query.Text, StringComparison.OrdinalIgnoreCase));
            matches = sort.SelectedIndex switch
            {
                1 => matches.OrderByDescending(p => p.Name), 2 => matches.OrderBy(p => p.EngineId).ThenBy(p => p.Version),
                3 => matches.OrderBy(p => p.File), _ => matches.OrderBy(p => p.Name)
            };
            string? current = selectedProject;
            list.Items.Clear();
            images.Clear();
            foreach (var project in matches)
            {
                var tile = new StackPanel { Width = 172 };
                var image = PreviewImage(ProjectImage(project), 89);
                image.Stretch = Stretch.UniformToFill;
                image.Height = 94;
                image.Margin = new(0);
                images.Add((project, image));
                tile.Children.Add(new Border { Child = image, Height = 94, ClipToBounds = true, CornerRadius = new(5) });
                tile.Children.Add(new TextBlock { Text = project.Name, FontWeight = FontWeights.SemiBold, FontSize = 16, Margin = new(0, 4, 0, 3), TextTrimming = TextTrimming.CharacterEllipsis });
                tile.Children.Add(new TextBlock { Text = $"v{project.ResolvedEngineVersion ?? project.Version}  ·  {project.Languages ?? project.Configuration}", Foreground = (Brush)FindResource("Muted"), TextTrimming = TextTrimming.CharacterEllipsis });
                tile.Children.Add(new TextBlock { Text = project.LastLaunch is { } date ? $"起動 {date.LocalDateTime:g}" : "起動履歴なし", Foreground = (Brush)FindResource("Muted"), FontSize = 12 });
                var item = new ListBoxItem { Content = tile, Tag = project };
                var menu = new ContextMenu { Background = (Brush)FindResource("Raised"), Foreground = Foreground };
                var available = preview || File.Exists(project.File);
                void MenuAction(string title, Action action, bool enabled = true)
                {
                    var command = new MenuItem { Header = title, IsEnabled = enabled, Foreground = Foreground };
                    command.Click += (_, _) => action();
                    menu.Items.Add(command);
                }
                MenuAction("エディタで開く", () => Open(project), available);
                MenuAction("フォルダーを開く", () => ShowInFolder(project), available);
                MenuAction("エンジンを変更", () => OpenMigration(project), available);
                MenuAction("プレビューを拡大", () => OpenPreview(project.Name, ProjectImage(project)));
                menu.Items.Add(new Separator());
                MenuAction("一覧から外す", () => _ = RemoveProject(project, false));
                MenuAction("ごみ箱へ移動", () => _ = RemoveProject(project, true), available);
                item.ContextMenu = menu;
                item.PreviewMouseRightButtonDown += (_, _) => list.SelectedItem = item;
                list.Items.Add(item);
                if (string.Equals(current, project.File, StringComparison.OrdinalIgnoreCase)) list.SelectedItem = item;
            }
            if (list.SelectedIndex < 0 && list.Items.Count > 0) list.SelectedIndex = 0;
            if (list.Items.Count == 0)
            {
                description.Text = projects.Count == 0 ? "新規作成するか、既存のプロジェクトを追加してください。" : "検索に一致するプロジェクトがありません。";
                open.IsEnabled = migrate.IsEnabled = enlarge.IsEnabled = remove.IsEnabled = recycle.IsEnabled = false;
            }
        }
        query.TextChanged += (_, _) => Reload();
        sort.SelectionChanged += (_, _) => Reload();
        Reload();
    }

    async Task RemoveProject(ProjectEntry project, bool recycle)
    {
        try
        {
            var protectedPaths = installed.Select(i => Path.GetDirectoryName(i.Manifest)!).Append(AppContext.BaseDirectory).ToArray();
            var root = recycle ? ProjectRemoval.Validate(project, projects, protectedPaths) : null;
            if (!Confirm(recycle ? "ごみ箱へ移動" : "登録解除", recycle
                ? $"フォルダー全体をごみ箱へ移動しますか？\n{root}" : $"一覧から「{project.Name}」を外しますか？\n{project.File}")) return;
            if (await Work(async token =>
            {
                EnsureTool();
                if (recycle)
                {
                    token.ThrowIfCancellationRequested();
                    root = ProjectRemoval.Validate(project, projects, protectedPaths);
                    await Task.Run(() => Microsoft.VisualBasic.FileIO.FileSystem.DeleteDirectory(root,
                        Microsoft.VisualBasic.FileIO.UIOption.OnlyErrorDialogs, Microsoft.VisualBasic.FileIO.RecycleOption.SendToRecycleBin,
                        Microsoft.VisualBasic.FileIO.UICancelOption.ThrowException), token);
                }
                try { await Distribution.Run(Tool, ["remove", project.File, ProjectRegistry], CancellationToken.None); }
                finally { Refresh(); }
                selectedProject = null;
            }, "プロジェクト一覧を更新しています…")) ShowPage(0);
        }
        catch (Exception ex) { Error(ex); }
    }

    void CatalogPage(StackPanel panel)
    {
        var options = Card(panel, "配布カタログ");
        var url = Field(options, "HTTPS URL", engineCatalog);
        options.Children.Add(Row(Primary("最新版を取得", async () =>
        {
            if (await Work(async token =>
            {
                engineReleases = await Distribution.LoadCatalog(url.Text.Trim(), token);
                engineCatalog = url.Text.Trim();
                localCatalogRoot = null;
                Directory.CreateDirectory(Distribution.DataRoot);
                File.WriteAllText(CatalogOverride, engineCatalog);
            }, "エンジンの一覧を取得しています…")) ShowPage(1);
        }), Action("ローカルカタログを開く", async () =>
        {
            var file = ChooseFile(this, "リリースカタログ|*.json");
            if (file != null && await Work(token => LoadLocalCatalog(file, token), "カタログを読み込んでいます…")) ShowPage(1);
        })));
        if (localCatalogRoot is not null) options.Children.Add(Text($"ローカル配布元: {localCatalogRoot}"));
        var available = Card(panel, "バージョン");
        var list = List(available, 155, "エンジンの配布バージョン");
        list.ItemsSource = engineReleases;
        var notes = Field(available, "リリースノート", readOnly: true);
        notes.Height = 96;
        notes.VerticalScrollBarVisibility = ScrollBarVisibility.Auto;
        var target = Field(available, "保存先の親フォルダー", engineFolder);
        target.TextChanged += (_, _) => engineFolder = target.Text;
        var path = Text("");
        available.Children.Add(path);
        var install = Primary("選択したバージョンをインストール", async () =>
        {
            if (list.SelectedItem is Release release) await InstallEngine(release, target.Text);
        });
        void Update()
        {
            var release = list.SelectedItem as Release;
            notes.Text = release?.Changes ?? "カタログを取得すると、配布バージョンを選べます。";
            path.Text = release is null ? "" : $"保存先: {Path.Combine(target.Text, $"{release.Id}-{release.Version}-{release.Configuration}")}";
            install.IsEnabled = release is not null && !string.IsNullOrWhiteSpace(target.Text);
        }
        list.SelectionChanged += (_, _) => Update();
        target.TextChanged += (_, _) => Update();
        available.Children.Add(Row(Action("保存先を選択", () => Browse(target)), install));
        list.SelectedIndex = engineReleases.Length > 0 ? 0 : -1;
        Update();
    }

    async Task LoadLocalCatalog(string file, CancellationToken token)
    {
        engineReleases = await Distribution.LoadLocalCatalog(file, token);
        localCatalogRoot = Path.GetDirectoryName(Path.GetFullPath(file));
    }
    async Task<bool> InstallEngine(Release release, string folder)
    {
        var packageRoot = localCatalogRoot;
        if (!await Work(async token =>
        {
            EnsureTool();
            var progress = new Progress<Distribution.InstallStatus>(step =>
            {
                string label = step.Phase switch
                {
                    Distribution.InstallPhase.Download => $"1/4  ダウンロード  {step.Bytes / 1048576.0:F1} / {step.TotalBytes / 1048576.0:F1} MiB",
                    Distribution.InstallPhase.Verify => "2/4  ZIPを検証中",
                    Distribution.InstallPhase.Extract => "3/4  ファイルを展開中",
                    Distribution.InstallPhase.Register => "4/4  エンジンを登録中",
                    _ => "インストール完了"
                };
                SetProgress($"NexusEngine {release.Version}  |  {label}" + (step.Percent is int percent ? $"  {percent}%" : ""), step.Percent);
            });
            await Task.Run(() => Distribution.Install(release, folder, Tool, null, token, engineRegistry: EngineRegistry,
                localCatalogRoot: packageRoot, phases: progress), token);
            Refresh();
        }, $"NexusEngine {release.Version} をインストールしています…")) return false;
        ShowPage(4);
        return true;
    }

    void EnginesPage(StackPanel panel)
    {
        var section = Card(panel, "ローカルのエンジン");
        var list = List(section, 255, "インストール済みエンジン");
        list.ItemsSource = installed.ToArray();
        var info = Text("");
        section.Children.Add(info);
        var uninstall = Action("アンインストール", async () =>
        {
            if (list.SelectedItem is not Installed engine || engine.Association != "installed") return;
            int affected = projects.Count(p => p.Association == engine.Association && p.EngineId == engine.Id && p.Version == engine.Version);
            if (!Confirm("エンジンの削除", $"{engine.Version} を削除しますか？\n{engine.Manifest}\nこの版を使用するプロジェクト: {affected} 件")) return;
            if (await Work(async token =>
            {
                EnsureTool();
                await Task.Run(() => Distribution.UninstallEngine(engine, Tool, EngineRegistry, token), token);
                Refresh();
            }, $"NexusEngine {engine.Version} を削除しています…")) ShowPage(4);
        });
        var remove = Action("登録のみ解除", async () =>
        {
            if (list.SelectedItem is not Installed engine || !Confirm("登録解除", $"登録を解除しますか？\n{engine.Manifest}")) return;
            if (await Work(async token => { EnsureTool(); await Distribution.Run(Tool, ["engine-remove", engine.Manifest, EngineRegistry], token); Refresh(); },
                "エンジン登録を解除しています…")) ShowPage(4);
        });
        section.Children.Add(Row(Action("一覧を更新", () => { Refresh(); ShowPage(4); }), Primary("既存エンジンを登録", async () =>
        {
            var file = ChooseFile(this, "Nexus engine|*.nxengine");
            if (file is not null && await Work(async token => { EnsureTool(); await Distribution.Run(Tool, ["engine-register", file, EngineRegistry], token); Refresh(); },
                "エンジンを登録しています…")) ShowPage(4);
        }), uninstall, remove));
        list.SelectionChanged += (_, _) =>
        {
            var item = list.SelectedItem as Installed;
            info.Text = item is null ? "登録済みのエンジンがありません。" : $"{item.Association}  ·  {item.Manifest}";
            uninstall.IsEnabled = item?.Association == "installed";
            remove.IsEnabled = item is not null;
        };
        uninstall.IsEnabled = remove.IsEnabled = false;
        if (installed.Count > 0) list.SelectedIndex = 0;
        else info.Text = "登録済みのエンジンがありません。";
    }
}
