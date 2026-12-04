using System.Security.Cryptography;
using System.Text.Json;
using System.Diagnostics;

namespace NexusLauncher;

public sealed record OwnedInstallation(int SchemaVersion, string Kind, string Root, string Identity,
    Dictionary<string, string> Files, string[] Directories);

// 所有範囲・ハッシュ・リンク・ロックを全件検証してから、ファイル単位で削除する。
public static class InstallationFiles
{
    public static string Canonical(string path) => Path.GetFullPath(path).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
    public static bool Same(string first, string second) => Canonical(first).Equals(Canonical(second), StringComparison.OrdinalIgnoreCase);
    public static void NoRunningExecutables(string root)
    {
        var prefix = Canonical(root) + Path.DirectorySeparatorChar;
        foreach (var process in Process.GetProcesses())
        {
            using (process)
            {
                string? executable;
                try { executable = process.MainModule?.FileName; }
                catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException) { continue; }
                if (executable != null && Path.GetFullPath(executable).StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
                    throw new IOException($"この配置のアプリケーションが実行中です。終了してから再試行してください: {executable}");
            }
        }
    }
    public static void NoLinks(string path)
    {
        for (var current = Path.GetFullPath(path); !string.IsNullOrEmpty(current); current = Path.GetDirectoryName(current))
            if ((Directory.Exists(current) || File.Exists(current)) && (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                throw new IOException($"リンクを含む配置は削除できません: {current}");
    }
    static (List<string> Files, List<string> Directories) Scan(string root)
    {
        NoLinks(root);
        var files = new List<string>(); var directories = new List<string>();
        var pending = new Stack<DirectoryInfo>(); pending.Push(new(root));
        while (pending.TryPop(out var directory))
        {
            NoLink(directory.FullName);
            foreach (var entry in directory.EnumerateFileSystemInfos())
            {
                // 列挙情報の属性を使い、各ファイルからルートまでの再走査を省く。
                if ((entry.Attributes & FileAttributes.ReparsePoint) != 0)
                    throw new IOException($"リンクを含む配置は削除できません: {entry.FullName}");
                if (entry is DirectoryInfo child) { directories.Add(Path.GetRelativePath(root, child.FullName)); pending.Push(child); }
                else files.Add(Path.GetRelativePath(root, entry.FullName));
            }
        }
        return (files, directories);
    }
    static void NoLink(string path)
    {
        if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            throw new IOException($"リンクを含む配置は削除できません: {path}");
    }
    public static OwnedInstallation Capture(string root, string kind, string identity)
    {
        root = Canonical(root);
        var tree = Scan(root);
        var files = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var relative in tree.Files)
        {
            using var stream = File.OpenRead(Distribution.Within(root, relative));
            files.Add(relative, Convert.ToHexString(SHA256.HashData(stream)));
        }
        return new(1, kind, root, identity, files, tree.Directories.ToArray());
    }
    public static void Save(string path, OwnedInstallation receipt)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
        var temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try { File.WriteAllText(temporary, JsonSerializer.Serialize(receipt, Distribution.Json)); File.Move(temporary, path, false); }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
    public static OwnedInstallation Load(string path, string root, string kind)
    {
        NoLinks(path);
        var receipt = JsonSerializer.Deserialize<OwnedInstallation>(File.ReadAllText(path), Distribution.Json) ?? throw new InvalidDataException("インストール記録が不正です。");
        if (receipt.SchemaVersion != 1 || receipt.Kind != kind || !Same(receipt.Root, root) || receipt.Files is null || receipt.Directories is null || receipt.Files.Count == 0)
            throw new InvalidDataException("インストール記録と削除先が一致しません。");
        return receipt;
    }
    public static DeletionPlan Prepare(OwnedInstallation receipt, bool lockFiles = true, string? marker = null,
        CancellationToken token = default, bool requireComplete = false)
        => new(receipt, lockFiles, marker, token, requireComplete);

    public sealed class DeletionPlan : IDisposable
    {
        readonly List<(string Path, FileStream Stream)> files = [];
        readonly string[] directories;
        readonly string root;
        internal DeletionPlan(OwnedInstallation receipt, bool lockFiles, string? marker, CancellationToken token, bool requireComplete)
        {
            root = Canonical(receipt.Root);
            NoLinks(root);
            var expected = new Dictionary<string, string>(receipt.Files, StringComparer.OrdinalIgnoreCase);
            if (marker != null)
            {
                var path = Distribution.Within(root, marker);
                expected.Add(marker, Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path))));
            }
            var allowedDirectories = new HashSet<string>(receipt.Directories, StringComparer.OrdinalIgnoreCase);
            foreach (var relative in expected.Keys.Concat(allowedDirectories)) Distribution.Within(root, relative);
            var tree = Scan(root);
            if (tree.Files.Any(file => !expected.ContainsKey(file)) || tree.Directories.Any(dir => !allowedDirectories.Contains(dir)))
                throw new IOException("追加されたファイルやフォルダーがあります。削除対象外のデータを移動してから再試行してください。");
            if (requireComplete && tree.Files.Count != expected.Count)
                throw new IOException("旧版SDKのファイル一覧が一致しません。");
            directories = tree.Directories.Select(dir => Distribution.Within(root, dir)).OrderByDescending(path => path.Length).ToArray();
            try
            {
                var work = new (string Relative, string Path, FileStream Stream)[tree.Files.Count];
                for (int index = 0; index < tree.Files.Count; ++index)
                {
                    token.ThrowIfCancellationRequested();
                    var relative = tree.Files[index];
                    var path = Distribution.Within(root, relative);
                    NoLink(path);
                    if ((File.GetAttributes(path) & FileAttributes.ReadOnly) != 0) throw new IOException($"読み取り専用ファイルがあります: {path}");
                    var stream = new FileStream(path, FileMode.Open, FileAccess.Read, lockFiles ? FileShare.Delete : FileShare.ReadWrite | FileShare.Delete, 65536, FileOptions.SequentialScan);
                    files.Add((path, stream));
                    work[index] = (relative, path, stream);
                }
                // ロックを保ったまま制限付き並列で検証し、所有外・更新済みファイルの保護は維持する。
                Parallel.ForEach(work, new ParallelOptions { CancellationToken = token, MaxDegreeOfParallelism = 4 }, file =>
                {
                    if (!Convert.ToHexString(SHA256.HashData(file.Stream)).Equals(expected[file.Relative], StringComparison.OrdinalIgnoreCase))
                        throw new IOException($"インストール後に変更されたファイルを保護しました: {file.Path}");
                });
                // ファイルのロックだけでは検出できない、実行中のEXEのメモリー配置も確認する。
                if (lockFiles) NoRunningExecutables(root);
            }
            catch (AggregateException error) { Dispose(); throw error.Flatten().InnerExceptions[0]; }
            catch { Dispose(); throw; }
        }
        public void Delete()
        {
            NoLinks(root);
            foreach (var file in files) { NoLinks(file.Path); File.Delete(file.Path); }
            Dispose();
            foreach (var directory in directories) Directory.Delete(directory, false);
            Directory.Delete(root, false);
        }
        public void Dispose() { foreach (var file in files) file.Stream.Dispose(); files.Clear(); }
    }
}
