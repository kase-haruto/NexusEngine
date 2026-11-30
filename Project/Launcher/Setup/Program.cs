using System.Diagnostics;
using System.IO.Compression;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using NexusLauncher;

internal static class Program
{
    [STAThread]
    static void Main(string[] args)
    {
        if (args is ["--wait-for", var id] && int.TryParse(id, out int previousId))
        {
            try
            {
                using var previous = Process.GetProcessById(previousId);
                if (!previous.WaitForExit(30000)) throw new IOException("更新元のランチャーを終了してから再試行してください。");
            }
            catch (ArgumentException) { }
            catch (Exception ex) { MessageBox.Show(ex.Message, "ランチャーの更新"); return; }
        }
        var app = new Application();
        app.Resources.MergedDictionaries.Add(new ResourceDictionary { Source = new Uri("LauncherTheme.xaml", UriKind.Relative) });
        Brush Theme(string key) => (Brush)app.FindResource(key);
        var window = new Window
        {
            Title = "NexusEngine Launcher Setup", Width = 620, Height = 370, MinWidth = 520, MinHeight = 330,
            WindowStartupLocation = WindowStartupLocation.CenterScreen, Background = Theme("Background"),
            Foreground = Theme("Text"), FontFamily = new("Segoe UI, Yu Gothic UI"), FontSize = 14
        };
        var panel = new StackPanel { Margin = new(28) };
        panel.Children.Add(new TextBlock { Text = "ランチャーのセットアップ", FontSize = 26, FontWeight = FontWeights.Bold, Foreground = Theme("Accent") });
        panel.Children.Add(new TextBlock { Text = "インストール先", Margin = new(0, 15, 0, 6) });
        panel.Children.Add(new TextBox { Text = LauncherInstallation.InstallationBase, IsReadOnly = true,
            TextWrapping = TextWrapping.Wrap, Padding = new(8), Background = Theme("Input"), Foreground = window.Foreground });
        var progress = new ProgressBar { Height = 10, Margin = new(0, 19, 0, 9), Foreground = Theme("Accent") };
        var status = new TextBlock { Text = "エンジンのバージョンはランチャー起動後に選べます。", TextWrapping = TextWrapping.Wrap, MinHeight = 44 };
        var button = new Button { Content = "インストール", Width = 155, Padding = new(10), HorizontalAlignment = HorizontalAlignment.Left,
            Foreground = Theme("Background"), Background = Theme("Accent"), FontWeight = FontWeights.SemiBold };
        panel.Children.Add(progress); panel.Children.Add(status); panel.Children.Add(button);
        window.Content = panel;
        bool installing = false;
        window.Closing += (_, e) => e.Cancel = installing;
        button.Click += async (_, _) =>
        {
            installing = true;
            button.IsEnabled = false;
            progress.Value = 0;
            try
            {
                var reporter = new Progress<(string Text, int? Value)>(step =>
                {
                    progress.IsIndeterminate = !step.Value.HasValue;
                    if (step.Value is int value) progress.Value = value;
                    status.Text = step.Text;
                });
                string launcher = await Task.Run(() => Install(reporter));
                using var started = Process.Start(new ProcessStartInfo(launcher) { UseShellExecute = true, WorkingDirectory = Path.GetDirectoryName(launcher)! });
                installing = false;
                window.Close();
            }
            catch (Exception ex) { status.Text = ex.Message; progress.IsIndeterminate = false; button.IsEnabled = true; }
            finally { installing = false; }
        };
        app.Run(window);
    }

    static string Install(IProgress<(string Text, int? Value)> progress)
    {
        using var lifecycleLock = new Mutex(false, @"Local\NexusEngine.LauncherLifecycle");
        bool locked = false;
        try
        {
            try { locked = lifecycleLock.WaitOne(0); }
            catch (AbandonedMutexException) { locked = true; }
            if (!locked) throw new IOException("別のインストールまたはアンインストールを実行中です。");
            using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("payload.zip")
                ?? throw new IOException("配布データがありません。Build-Distribution.ps1からビルドしてください。");
            var version = Path.Combine(LauncherInstallation.InstallationBase, Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(version);
            using (var archive = new ZipArchive(stream))
            {
                int completed = 0, lastPercent = -1;
                progress.Report(("ファイルを展開しています…", 0));
                foreach (var entry in archive.Entries)
                {
                    var path = Distribution.Within(version, entry.FullName.Replace('/', Path.DirectorySeparatorChar));
                    if (entry.FullName.EndsWith('/')) Directory.CreateDirectory(path);
                    else { Directory.CreateDirectory(Path.GetDirectoryName(path)!); entry.ExtractToFile(path, false); }
                    int percent = ++completed * 100 / archive.Entries.Count;
                    if (percent != lastPercent) { progress.Report(($"ファイルを展開しています…  {percent}%", percent)); lastPercent = percent; }
                }
            }
            var launcher = Path.Combine(version, "NexusLauncher.exe");
            if (!File.Exists(launcher)) throw new IOException("ランチャーが含まれていません。");
            progress.Report(("ランチャーを登録しています…", null));
            LauncherInstallation.Register(version);
            // 更新元の配置を残したまま、ユーザー単位のショートカットを新版へ向ける。
            var shellType = Type.GetTypeFromProgID("WScript.Shell") ?? throw new IOException("ショートカットを作成できません。");
            dynamic shell = Activator.CreateInstance(shellType)!;
            foreach (var directory in new[] { Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.StartMenu), "Programs"),
                Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory) })
            {
                if (!Directory.Exists(directory)) continue;
                dynamic shortcut = shell.CreateShortcut(Path.Combine(directory, "NexusEngine Launcher.lnk"));
                shortcut.TargetPath = launcher; shortcut.WorkingDirectory = version; shortcut.Save();
            }
            progress.Report(("インストール完了", 100));
            return launcher;
        }
        finally { if (locked) lifecycleLock.ReleaseMutex(); }
    }
}
