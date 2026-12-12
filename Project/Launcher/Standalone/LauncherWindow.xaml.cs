using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;

namespace NexusLauncher;

public partial class LauncherWindow : Window
{
    static readonly string[] PageNames = ["プロジェクト", "エンジンを入手", "新規プロジェクト", "Gitから追加", "インストール済み", "ランチャーの管理", "アカウント"];
    static readonly string[] Sections = ["WORKSPACE", "ENGINE CATALOG", "CREATE PROJECT", "SOURCE CONTROL", "ENGINE LIBRARY", "LAUNCHER SETTINGS", "ACCOUNT"];
    static readonly string[] NavigationGlyphs = ["\uE8B7", "\uE896", "\uE710", "\uE943", "\uE7B8", "\uE713", "\uE77B"];
    readonly Settings settings = Distribution.LoadSettings();
    readonly List<Installed> installed = [];
    readonly List<ProjectEntry> projects = [];
    readonly HashSet<string> promptedProjects = new(StringComparer.OrdinalIgnoreCase);
    readonly Dictionary<string, (DateTime Stamp, long Size, ImageSource? Image)> previews = new(StringComparer.OrdinalIgnoreCase);
    readonly CancellationTokenSource lifetime = new();
    readonly DispatcherTimer previewRefresh = new() { Interval = TimeSpan.FromSeconds(2) };
    readonly DispatcherTimer accountExpiry = new() { Interval = TimeSpan.FromSeconds(5) };
    Action? refreshVisiblePreviews;
    readonly bool preview;
    Release[] engineReleases = [], launcherReleases = [];
    string? localCatalogRoot, selectedProject, defaultEngineManifest;
    string engineCatalog;
    string engineFolder = Path.Combine(Distribution.LocalAppData, "NexusEngine", "Versions");
    CancellationTokenSource? operation;
    int activePage;
    bool exitRequested;

    string Tool => Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, settings.ProjectTool));
    string EngineRegistry => Path.Combine(Distribution.LocalAppData, "NexusEngine", "Engines", "Registry.json");
    string ProjectRegistry => Path.Combine(Distribution.LocalAppData, "NexusEngine", "Projects", "RecentProjects.json");
    static string CatalogOverride => Path.Combine(Distribution.DataRoot, "catalog.txt");

    public LauncherWindow(bool preview = false)
    {
        this.preview = preview;
        InitializeComponent();
        engineCatalog = !preview && File.Exists(CatalogOverride) ? File.ReadAllText(CatalogOverride).Trim() : settings.CatalogUrl;
        VersionText.Text = $"Launcher {settings.LauncherVersion}";
        for (int index = 0; index < PageNames.Length; index++)
        {
            int page = index;
            var button = Action(PageNames[page], () => ShowPage(page));
            button.HorizontalContentAlignment = HorizontalAlignment.Left;
            System.Windows.Automation.AutomationProperties.SetName(button, PageNames[page]);
            var label = new StackPanel { Orientation = Orientation.Horizontal };
            label.Children.Add(new TextBlock { Text = NavigationGlyphs[page], FontFamily = new FontFamily("Segoe MDL2 Assets"),
                Foreground = (Brush)FindResource("Accent"), Width = 25, VerticalAlignment = VerticalAlignment.Center });
            label.Children.Add(new TextBlock { Text = PageNames[page], VerticalAlignment = VerticalAlignment.Center });
            button.Content = label;
            Navigation.Children.Add(button);
        }
        CancelWork.Click += (_, _) => operation?.Cancel();
        Closing += (_, e) =>
        {
            if (operation is not null) { operation.Cancel(); e.Cancel = true; }
        };
        Closed += (_, _) => { previewRefresh.Stop(); accountExpiry.Stop(); lifetime.Cancel(); };
        accountExpiry.Tick += (_, _) =>
        {
            if (launcherAccount.Account is not null || operation is not null) return;
            accountExpiry.Stop();
            launcherAccount.SignOut();
            if (activePage is 5 or 6) ShowPage(activePage);
        };
        previewRefresh.Tick += (_, _) => refreshVisiblePreviews?.Invoke();
        if (!preview) previewRefresh.Start();
        if (!preview) Refresh();
        else
        {
            projects.Add(new(@"C:\Nexus\Orbit\Orbit.nxproject", "Orbit Studio", "1.7.1", "Release") { Languages = "C#", TemplateId = "basic-3d" });
            projects.Add(new(@"C:\Nexus\Sandbox\Sandbox.nxproject", "Sandbox", "1.7.0", "Release") { Languages = "C++", TemplateId = "blank" });
            installed.Add(new(@"C:\Nexus\Versions\nexus-1.7.1-Release\NexusEngine.nxengine", "nexus", "1.7.1", "Release"));
        }
        ShowPage(0);
        if (!preview) Loaded += async (_, _) => await CheckUpdates();
    }

    static TextBlock Text(string text, double size = 14) => new()
    {
        Text = text, FontSize = size, TextWrapping = TextWrapping.Wrap, Margin = new(0, 0, 0, 8)
    };
    static Button Action(string title, Action action)
    {
        var button = new Button { Content = title };
        button.Click += (_, _) => action();
        return button;
    }
    Button Primary(string title, Action action)
    {
        var button = Action(title, action);
        button.Background = (Brush)FindResource("Selection");
        button.BorderBrush = (Brush)FindResource("Accent");
        return button;
    }
    static WrapPanel Row(params UIElement[] children)
    {
        var row = new WrapPanel { Margin = new(0, 4, 0, 4) };
        foreach (var child in children) row.Children.Add(child);
        return row;
    }
    StackPanel Card(Panel parent, string title)
    {
        var content = new StackPanel();
        parent.Children.Add(new Border
        {
            Child = content, Background = (Brush)FindResource("Surface"), BorderBrush = (Brush)FindResource("Edge"),
            BorderThickness = new(1), CornerRadius = new(10), Padding = new(16), Margin = new(0, 0, 0, 12)
        });
        if (title.Length > 0) content.Children.Add(Text(title, 18));
        return content;
    }
    static TextBox Field(Panel parent, string label, string value = "", bool readOnly = false)
    {
        parent.Children.Add(Text(label));
        var field = new TextBox { Text = value, IsReadOnly = readOnly, TextWrapping = TextWrapping.Wrap, Margin = new(0, 0, 0, 9) };
        parent.Children.Add(field);
        return field;
    }
    static ListBox List(Panel parent, double height, string name)
    {
        var list = new ListBox { Height = height, Margin = new(0, 0, 0, 10) };
        System.Windows.Automation.AutomationProperties.SetName(list, name);
        parent.Children.Add(list);
        return list;
    }
    static string? ChooseFile(Window owner, string filter, string? directory = null)
    {
        var dialog = new OpenFileDialog { Filter = filter, CheckFileExists = true };
        if (directory is not null) dialog.InitialDirectory = directory;
        return dialog.ShowDialog(owner) == true ? dialog.FileName : null;
    }
    void Browse(TextBox field)
    {
        var dialog = new OpenFolderDialog();
        if (Directory.Exists(field.Text)) dialog.InitialDirectory = field.Text;
        if (dialog.ShowDialog(this) == true) field.Text = dialog.FolderName;
    }
    bool Confirm(string title, string message, string proceed = "続ける")
    {
        var dialog = new Window
        {
            Owner = this, Title = title, Width = 530, SizeToContent = SizeToContent.Height,
            ResizeMode = ResizeMode.NoResize, WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = Background, Foreground = Foreground, FontFamily = FontFamily, FontSize = FontSize, ShowInTaskbar = false
        };
        dialog.Resources.MergedDictionaries.Add(Resources);
        var body = new StackPanel { Margin = new(22) };
        body.Children.Add(Text(title, 20));
        body.Children.Add(Text(message));
        var cancel = Action("キャンセル", () => dialog.DialogResult = false);
        cancel.IsCancel = true;
        var buttons = Row(Primary(proceed, () => dialog.DialogResult = true), cancel);
        buttons.HorizontalAlignment = HorizontalAlignment.Right;
        body.Children.Add(buttons);
        dialog.Content = body;
        dialog.Loaded += (_, _) => cancel.Focus();
        return dialog.ShowDialog() == true;
    }
    void Error(Exception error) => MessageBox.Show(this, error.Message, "NexusEngine Launcher", MessageBoxButton.OK, MessageBoxImage.Error);
    void EnsureTool()
    {
        if (!File.Exists(Tool)) throw new IOException("NexusProjectTool.exe が見つかりません。配布版ランチャーで実行してください。");
    }

    void ShowPage(int page)
    {
        activePage = page;
        refreshVisiblePreviews = null;
        Heading.Text = PageNames[page];
        SectionText.Text = Sections[page];
        for (int index = 0; index < Navigation.Children.Count; index++)
        {
            var button = (Button)Navigation.Children[index];
            button.BorderBrush = index == page ? (Brush)FindResource("Accent") : Brushes.Transparent;
            button.Background = index == page ? (Brush)FindResource("Selection") : Brushes.Transparent;
        }
        var panel = new StackPanel();
        PageContent.Content = panel;
        switch (page)
        {
            case 0: ProjectsPage(panel); break;
            case 1: CatalogPage(panel); break;
            case 2: CreatePage(panel); break;
            case 3: GitPage(panel); break;
            case 4: EnginesPage(panel); break;
            case 5: LauncherPage(panel); break;
            case 6: AccountPage(panel); break;
        }
    }

    void Refresh()
    {
        installed.Clear();
        projects.Clear();
        defaultEngineManifest = null;
        if (File.Exists(EngineRegistry))
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(EngineRegistry));
            if (doc.RootElement.TryGetProperty("default", out var value)) defaultEngineManifest = value.GetString();
            foreach (var row in doc.RootElement.GetProperty("engines").EnumerateArray())
                installed.Add(new(row.GetProperty("manifest").GetString()!, row.GetProperty("id").GetString()!,
                    row.GetProperty("version").GetString()!, row.GetProperty("configuration").GetString()!, row.GetProperty("association").GetString()!));
        }
        if (!File.Exists(ProjectRegistry)) return;
        using var recent = JsonDocument.Parse(File.ReadAllText(ProjectRegistry));
        foreach (var row in recent.RootElement.GetProperty("projects").EnumerateArray())
        {
            var engine = row.GetProperty("engine");
            var id = engine.GetProperty("id").GetString()!;
            var association = engine.GetProperty("association").GetString()!;
            var version = engine.GetProperty("version").GetString()!;
            var match = installed.FirstOrDefault(item => item.Id == id && item.Association == association &&
                (version.Length == 0 || item.Version == version));
            projects.Add(ProjectPreviewMetadata.Read(new(row.GetProperty("file").GetString()!, row.GetProperty("name").GetString()!,
                version, match?.Configuration ?? "Release", id, association) { ResolvedEngineVersion = match?.Version }));
        }
    }

    async Task<bool> Work(Func<CancellationToken, Task> action, string message)
    {
        if (operation is not null) return false;
        using var current = CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
        operation = current;
        Navigation.IsEnabled = PageContent.IsEnabled = false;
        CancelWork.Visibility = Progress.Visibility = Visibility.Visible;
        Progress.IsIndeterminate = true;
        StatusText.Text = message;
        try { await action(current.Token); StatusText.Text = "完了しました。"; return true; }
        catch (OperationCanceledException) { StatusText.Text = "キャンセルしました。"; return false; }
        catch (Exception ex) { StatusText.Text = ex.Message; Error(ex); return false; }
        finally
        {
            operation = null;
            Navigation.IsEnabled = PageContent.IsEnabled = true;
            CancelWork.Visibility = Progress.Visibility = Visibility.Collapsed;
            if (exitRequested) Close();
        }
    }

    void SetProgress(string message, int? value)
    {
        StatusText.Text = message;
        Progress.IsIndeterminate = !value.HasValue;
        if (value.HasValue) Progress.Value = value.Value;
    }
    void RegisterProject()
    {
        var file = ChooseFile(this, "Nexus project|*.nxproject");
        if (file != null) _ = RegisterProject(file);
    }
    async Task RegisterProject(string file)
    {
        if (await Work(async token => { EnsureTool(); await Distribution.Run(Tool, ["register", file], token); Refresh(); selectedProject = file; }, "プロジェクトを登録しています…"))
            ShowPage(0);
    }

    ImageSource? LoadPreview(string? path)
    {
        if (string.IsNullOrWhiteSpace(path)) return null;
        try
        {
            var file = new FileInfo(path);
            if (!file.Exists) return null;
            if (previews.TryGetValue(path, out var cached) && cached.Stamp == file.LastWriteTimeUtc && cached.Size == file.Length) return cached.Image;
            var image = PreviewImages.Read(file);
            if (previews.Count >= 96) previews.Clear();
            previews[path] = (file.LastWriteTimeUtc, file.Length, image);
            return image;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or NotSupportedException or ArgumentException) { return null; }
    }
    ImageSource? ProjectImage(ProjectEntry project) => LoadPreview(ProjectPreviewMetadata.ProjectImage(project))
        ?? LoadPreview(ProjectPreviewMetadata.DefaultImage(project)) ?? LoadPreview(ProjectPreviewMetadata.BundledImage(project))
        ?? LoadPreview(Path.Combine(AppContext.BaseDirectory, "PreviewAssets", "project.png"));
    static Image PreviewImage(ImageSource? source, double height) => new() { Source = source, Height = height, Stretch = Stretch.Uniform, Margin = new(0, 0, 0, 8) };
    void OpenPreview(string title, ImageSource? source)
    {
        if (source is null) return;
        new Window { Owner = this, Title = title, Width = 900, Height = 580, WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Background = Background, Content = new Image { Source = source, Stretch = Stretch.Uniform, Margin = new(18) } }.ShowDialog();
    }

    public async Task SavePreviews(string directory, string? catalog)
    {
        if (Directory.Exists(directory)) throw new IOException("プレビュー保存先が既に存在します。");
        Directory.CreateDirectory(directory);
        if (catalog is not null) await LoadLocalCatalog(catalog, default);
        foreach (var width in new[] { 1180, 900 })
        {
            Width = width;
            Height = width == 1180 ? 790 : 640;
            for (int page = 0; page < PageNames.Length; page++)
            {
                ShowPage(page);
                await System.Windows.Threading.Dispatcher.Yield(DispatcherPriority.ApplicationIdle);
                Frame.UpdateLayout();
                var image = new RenderTargetBitmap((int)Math.Ceiling(Frame.ActualWidth), (int)Math.Ceiling(Frame.ActualHeight), 96, 96, PixelFormats.Pbgra32);
                image.Render(Frame);
                var png = new PngBitmapEncoder();
                png.Frames.Add(BitmapFrame.Create(image));
                using var file = File.Create(Path.Combine(directory, $"page-{page}-{width}.png"));
                png.Save(file);
            }
        }
    }
}

