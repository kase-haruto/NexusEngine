using NexusLauncher;
using System.Text.Json;

/*-----------------------------------------------------------------------------------------
 * ProjectCreationTests
 * - 実CLIによる最小Project生成と、WPFで使うPreview画像の読込みを検証する
 * - 個人Registryやインストール済みSDKを変更しない
 *---------------------------------------------------------------------------------------*/
static class ProjectCreationTests
{
    internal static async Task Run(string root, string manifest, string tool)
    {
        Directory.CreateDirectory(root);
        var engine = new Installed(manifest, "test", "test", "Debug", "development");
        var templates = await ProjectCreationService.Templates(tool, engine, default);
        Check(templates.Length == 2 && templates.All(t => t.CanCreate), "Expected two usable project templates.");
        Check(templates.Select(t => t.Name).Order().SequenceEqual(new[] { "Basic Level", "Empty" }), "Display names differ.");
        foreach (var template in templates)
        {
            // 表示名を変えても同じIDのTemplateが生成される。
            var file = await ProjectCreationService.Create(tool, engine, template with { Name = "renamed" }, root, "日本語 " + template.Id, default);
            using var project = JsonDocument.Parse(File.ReadAllText(file));
            Check(!project.RootElement.TryGetProperty("modules", out var modules) || modules.GetArrayLength() == 0, "Unexpected game module.");
            var directory = Path.GetDirectoryName(file)!;
            var level = File.ReadAllLines(Path.Combine(directory, "Levels/Startup.level"));
            var entities = level.Where(l => l.StartsWith("ENTITY ")).ToArray();
            Check(template.Id == "blank" ? entities.Length == 0 : entities.Length == 2 && entities[0].EndsWith("\"Camera\"") && entities[1].EndsWith("\"Directional Light\""), "Unexpected scene entity.");
            Check(!Directory.EnumerateFiles(directory, "*", SearchOption.AllDirectories).Any(p => Path.GetExtension(p) is ".cs" or ".cpp" or ".h" or ".vcxproj"), "Demo or source code was copied.");
            Check(Directory.Exists(Path.Combine(directory, "Assets")), "Missing Assets directory.");
            var image = PreviewImages.Read(new FileInfo(template.PreviewImage));
            Check(image is { PixelWidth: 960, PixelHeight: 540 }, "Preview asset cannot be decoded.");
            try { await ProjectCreationService.Create(tool, engine, template, root, "日本語 " + template.Id, default); throw new Exception("Existing project was overwritten."); }
            catch (IOException) { }
        }
        var unknown = templates[0] with { PreviewKind = "future-runtime" };
        Check(!PreviewImages.Supports(unknown) && unknown.CanCreate, "Unknown preview blocked creation.");
        Check(PreviewImages.Read(new FileInfo(Path.Combine(root, "missing.png"))) is null, "Missing preview did not fall back.");
        var corrupt = Path.Combine(root, "bad.png");
        File.WriteAllText(corrupt, "not an image");
        Check(PreviewImages.Read(new FileInfo(corrupt)) is null, "Corrupt preview did not fall back.");
        Console.WriteLine("PASS: two minimal projects, Unicode paths, stable IDs, no demo source, and preview loading and fallback.");
    }
    static void Check(bool value, string message) { if (!value) throw new Exception(message); }
}
