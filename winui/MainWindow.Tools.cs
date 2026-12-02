using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Windows.Graphics.Imaging;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace CubiomesViewer.WinUI;

public sealed partial class MainWindow
{
    private async void OpenAnalysis(object sender, RoutedEventArgs e)
    {
        if (DisplayedRequest is not { } request) return;
        try
        {
            var dialog = new AnalysisDialog(request, DisplayedVersion ?? request.Generator) { XamlRoot = Content.XamlRoot };
            if (await dialog.ShowAsync() == ContentDialogResult.Primary && dialog.Selection is { } result)
                ApplySeedAndCenter(result.Seed, result.X, result.Z);
        }
        catch (Exception ex) { ShowMessage("无法打开分析工具", ex.Message); }
    }

    private async void ExportMap(object sender, RoutedEventArgs e)
    {
        if (DisplayedRequest is not { } request || DisplayedPixels is not { } pixels) return;
        var markers = _markers;
        try
        {
            var picker = new FileSavePicker { SuggestedFileName = $"map-{request.Seed}-{request.X}-{request.Z}" };
            picker.FileTypeChoices.Add("PNG 图像", new[] { ".png" });
            InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
            var file = await picker.PickSaveFileAsync();
            if (file == null) return;
            if (markers.Count > 0)
            {
                pixels = (byte[])pixels.Clone();
                foreach (var marker in markers) PaintMarker(pixels, request, marker);
            }
            using var transaction = await file.OpenTransactedWriteAsync();
            transaction.Stream.Size = 0;
            var encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, transaction.Stream);
            encoder.SetPixelData(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Ignore, (uint)request.Width,
                (uint)request.Height, 96, 96, pixels);
            await encoder.FlushAsync();
            await transaction.CommitAsync();
            ShowMessage("已导出地图", file.Path, InfoBarSeverity.Success);
        }
        catch (Exception ex) { ShowMessage("地图导出失败", ex.Message); }
    }

    private static void PaintMarker(byte[] pixels, NativeMapRequest r, MapStructure marker)
    {
        int cx = (marker.X - r.X) / r.Scale, cz = (marker.Z - r.Z) / r.Scale;
        for (int dz = -3; dz <= 3; dz++)
        for (int dx = -3; dx <= 3; dx++)
        {
            int x = cx + dx, z = cz + dz, distance = dx * dx + dz * dz;
            if (distance > 9 || x < 0 || x >= r.Width || z < 0 || z >= r.Height) continue;
            int offset = 4 * (z * r.Width + x);
            pixels[offset] = 0;
            pixels[offset + 1] = distance > 5 ? (byte)0 : (byte)215;
            pixels[offset + 2] = distance > 5 ? (byte)0 : (byte)255;
        }
    }
}
