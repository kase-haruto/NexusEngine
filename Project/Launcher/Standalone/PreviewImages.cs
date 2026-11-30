using System.Windows.Media.Imaging;

namespace NexusLauncher;

internal static class PreviewImages
{
    internal static bool Supports(ProjectTemplateDescriptor template) => template.PreviewKind is "image" or "thumbnail";

    internal static BitmapSource? Read(FileInfo file)
    {
        try
        {
            if (!file.Exists || file.Length > 8 * 1024 * 1024) return null;
            using var stream = file.Open(FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            var decoder = BitmapDecoder.Create(stream, BitmapCreateOptions.DelayCreation, BitmapCacheOption.OnDemand);
            var frame = decoder.Frames[0];
            if (frame.PixelWidth > 4096 || frame.PixelHeight > 4096) return null;
            stream.Position = 0;
            var image = new BitmapImage();
            image.BeginInit();
            image.CacheOption = BitmapCacheOption.OnLoad;
            image.StreamSource = stream;
            image.EndInit();
            image.Freeze();
            return image;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or NotSupportedException or ArgumentException
            or InvalidOperationException or System.Runtime.InteropServices.ExternalException) { return null; }
    }
}
