using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace NexusLauncher;

internal static class EngineReleaseProcess
{
    const string ScriptDirectory = "Project/Tools/Project";

    [DllImport("kernel32.dll", ExactSpelling = true)]
    static extern uint GetOEMCP();

    public static string? FindRepository(string start)
    {
        // A Launcher built inside the checkout can offer its own source as the default.
        for (DirectoryInfo? directory = new(start); directory is not null; directory = directory.Parent)
        {
            if (IsRepository(directory.FullName))
                return directory.FullName;
        }
        return null;
    }

    public static bool IsRepository(string path) => Path.IsPathFullyQualified(path) &&
        File.Exists(Path.Combine(path, "NexusEngine.slnx")) &&
        File.Exists(Path.Combine(path, "NexusEngine.PackageSource.nxengine")) &&
        File.Exists(Path.Combine(path, "release-policy.json")) &&
        File.Exists(Path.Combine(path, ScriptDirectory, "Release-Common.ps1")) &&
        File.Exists(Path.Combine(path, ScriptDirectory, "Publish-EngineRelease.ps1")) &&
        File.Exists(Path.Combine(path, ScriptDirectory, "Start-EngineRelease.ps1"));

    public static string? SelectSource(IEnumerable<Installed> engines, string? defaultManifest, string launcherDirectory,
        string? previousSource)
    {
        var sources = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var engine in engines)
        {
            if (engine.Association != "development" || !Path.IsPathFullyQualified(engine.Manifest) || !File.Exists(engine.Manifest))
                continue;
            if (FindRepository(Path.GetDirectoryName(engine.Manifest)!) is not { } repository)
                continue;
            if (string.Equals(defaultManifest, engine.Manifest, StringComparison.OrdinalIgnoreCase))
                return repository;
            sources.Add(repository);
        }
        if (sources.Count == 1) return sources.Single();
        if (sources.Count > 1) return null;

        // Reuse the old Launcher setting on this PC when there is no registered development checkout.
        return FindRepository(launcherDirectory) ??
            (previousSource is not null && IsRepository(previousSource) ? previousSource : null);
    }

    public static async Task<int> RunAsync(string repository, string script, Action<string, bool> output,
        CancellationToken cancellation, params string[] arguments)
    {
        var powershell = Environment.GetEnvironmentVariable("PATH")?.Split(Path.PathSeparator)
            .Where(path => Path.IsPathFullyQualified(path))
            .Select(path => Path.Combine(path, "pwsh.exe"))
            .FirstOrDefault(File.Exists);
        // PowerShell on Windows falls back to the system OEM code page when started without a console.
        var encoding = powershell is not null ? Encoding.UTF8 : CodePagesEncodingProvider.Instance.GetEncoding((int)GetOEMCP()) ?? Encoding.UTF8;
        var startInfo = new ProcessStartInfo
        {
            FileName = powershell ?? Path.Combine(Environment.SystemDirectory, "WindowsPowerShell/v1.0/powershell.exe"),
            WorkingDirectory = repository,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = encoding,
            StandardErrorEncoding = encoding
        };
        foreach (var argument in new[] { "-NoLogo", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
            "-File", Path.Combine(repository, ScriptDirectory, script) }.Concat(arguments))
            startInfo.ArgumentList.Add(argument);

        // Authentication uses credentials already available to the script. There is no terminal for sign-in prompts.
        startInfo.Environment["GIT_TERMINAL_PROMPT"] = "0";
        startInfo.Environment["GCM_INTERACTIVE"] = "Never";
        startInfo.Environment["CI"] = "1";
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        timeout.CancelAfter(TimeSpan.FromHours(2));
        timeout.Token.ThrowIfCancellationRequested();
        using var process = Process.Start(startInfo) ?? throw new InvalidOperationException("PowerShell を起動できませんでした。");
        // Drain both pipes concurrently, including lines buffered when the child exits.
        try
        {
            await Task.WhenAll(ReadAsync(process.StandardOutput, false), ReadAsync(process.StandardError, true),
                process.WaitForExitAsync(timeout.Token)).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            try { process.Kill(entireProcessTree: true); }
            catch (InvalidOperationException) when (process.HasExited) { }
            if (!cancellation.IsCancellationRequested) throw new TimeoutException("配布処理が制限時間（2時間）を超えました。公開状態を確認してください。");
            throw;
        }
        return process.ExitCode;

        async Task ReadAsync(StreamReader reader, bool error)
        {
            while (await reader.ReadLineAsync(timeout.Token).ConfigureAwait(false) is { } line)
                output(line, error);
        }
    }
}

internal sealed class EngineReleaseLog(StreamWriter writer)
{
    readonly object gate = new();
    readonly Queue<string> tail = new();
    string stage = "PowerShell の起動";
    string? writeError;
    long revision;

    public void Append(string line, bool error = false)
    {
        lock (gate)
        {
            if (!error && line.StartsWith("=== ", StringComparison.Ordinal) &&
                line.EndsWith(" ===", StringComparison.Ordinal) && line.Length > 8)
                stage = line[4..^4];
            var entry = error ? $"[stderr] {line}" : line;
            try
            {
                if (writeError is null) writer.WriteLine(entry);
            }
            catch (IOException ex)
            {
                // Continue draining the subprocess even if the disk becomes unavailable.
                writeError = ex.Message;
            }
            tail.Enqueue(entry.Length > 2000 ? entry[..2000] + "…" : entry);
            if (tail.Count > 120) tail.Dequeue();
            revision++;
        }
    }

    public (long Revision, string Stage, string? WriteError, string? Tail) Read(long lastRevision)
    {
        lock (gate)
            return (revision, stage, writeError, lastRevision == revision ? null : string.Join(Environment.NewLine, tail));
    }
}
