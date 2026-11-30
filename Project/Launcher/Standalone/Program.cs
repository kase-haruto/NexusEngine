using System.IO;
using System.Windows;

namespace NexusLauncher;

internal static class Program
{
    [STAThread]
    static void Main(string[] args)
    {
        using var instance = new Mutex(true, @"Local\NexusEngine.DistributionLauncher", out var first);
        if (!first && !args.Contains("--preview"))
        {
            MessageBox.Show("ランチャーは既に起動しています。", "NexusEngine");
            return;
        }
        try
        {
            if (args is ["--uninstall"])
            {
                if (MessageBox.Show("NexusEngine Launcherを削除しますか？エンジンとプロジェクトは保持します。",
                    "ランチャーの削除", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) == MessageBoxResult.Yes)
                    LauncherInstallation.StartUninstall(AppContext.BaseDirectory);
                return;
            }
            var app = new Application();
            var preview = args.Length is 2 or 3 && args[0] == "--preview";
            var window = new LauncherWindow(preview);
            if (preview) window.Loaded += async (_, _) =>
            {
                try { await window.SavePreviews(args[1], args.Length == 3 ? args[2] : null); }
                catch (Exception ex) { Console.Error.WriteLine(ex); Environment.ExitCode = 1; }
                finally { window.Close(); }
            };
            app.Run(window);
        }
        catch (Exception ex) { MessageBox.Show(ex.Message, "NexusEngine Launcher"); }
    }
}
