using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Security.Cryptography;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Cubiomes.Profile;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Foundation;
using Windows.Storage.Pickers;
using Windows.System;
using WinRT.Interop;

namespace CubiomesViewer.WinUI;

public sealed record MapChoice(int Id, string Name);

public sealed partial class MainWindow : Window
{
    // Display-facing properties used by the analysis and export commands.
    private NativeMapRequest? DisplayedRequest { get; set; }
    private byte[]? DisplayedPixels { get; set; }
    private string? DisplayedVersion { get; set; }

    private sealed record ProfileSelection(string? Path, bool SingleFile, string? ProfileId);
    private static readonly int[] Scales = { 1, 4, 16, 64, 256 };
    private static readonly string[] LayerNames =
        { "生物群系", "温度", "湿度", "大陆性", "侵蚀", "深度", "奇异性" };
    private static readonly string SelectionFile = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CubiomesViewer", "winui-profile.json");
    private const int WorldLimit = 30_000_000;

    private readonly SemaphoreSlim _renderLock = new(1, 1);
    private CancellationTokenSource? _renderCancellation;
    private ProfileSelection _selection = new(null, false, null);
    private IReadOnlyList<MapStructure> _markers = Array.Empty<MapStructure>();
    private long _seed;
    private int _centerX, _centerZ, _height = 64, _scale = 4;
    private int _sampleSequence;
    private bool _loaded, _changingLists, _closed;
    private bool? _wide;
    private uint? _pointerId;
    private Point _pointerStart;
    private NativeMapRequest? _gestureRequest;
    private bool _dragged;
    private SessionWindow? _sessionWindow;

    public MainWindow()
    {
        InitializeComponent();
        Closed += (_, _) =>
        {
            _closed = true;
            _renderCancellation?.Cancel();
            _sessionWindow?.Close();
        };
    }

    private void OpenSessionWindow(object sender, RoutedEventArgs e)
    {
        if (_sessionWindow == null)
        {
            _sessionWindow = new SessionWindow();
            _sessionWindow.Closed += (_, _) => _sessionWindow = null;
        }
        _sessionWindow.Activate();
    }

    private void WindowLoaded(object sender, RoutedEventArgs e)
    {
        if (_loaded) return;
        _loaded = true;
        try
        {
            if (File.Exists(SelectionFile))
                _selection = JsonSerializer.Deserialize<ProfileSelection>(File.ReadAllText(SelectionFile)) ?? _selection;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            ShowMessage("无法读取上次使用的版本配置", ex.Message, InfoBarSeverity.Warning);
        }
        LoadProfiles(_selection.ProfileId);
    }

    private void LayoutSizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (Workspace is null) return;
        bool wide = e.NewSize.Width >= 740;
        if (_wide == wide) return;
        _wide = wide;
        Workspace.DisplayMode = wide ? SplitViewDisplayMode.Inline : SplitViewDisplayMode.Overlay;
        Workspace.IsPaneOpen = wide;
    }

    private void TogglePane(object sender, RoutedEventArgs e) => Workspace.IsPaneOpen = !Workspace.IsPaneOpen;

    private async void PickProfileFile(object sender, RoutedEventArgs e)
    {
        try
        {
            var picker = new FileOpenPicker();
            picker.FileTypeFilter.Add(".json");
            InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
            var file = await picker.PickSingleFileAsync();
            if (file == null) return;
            LoadProfiles(null, new(file.Path, true, null));
        }
        catch (Exception ex) { ShowMessage("无法打开配置文件", ex.Message); }
    }

    private async void PickProfileDirectory(object sender, RoutedEventArgs e)
    {
        try
        {
            var picker = new FolderPicker();
            picker.FileTypeFilter.Add("*");
            InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
            var folder = await picker.PickSingleFolderAsync();
            if (folder == null) return;
            LoadProfiles(null, new(folder.Path, false, null));
        }
        catch (Exception ex) { ShowMessage("无法打开配置目录", ex.Message); }
    }

    private void UseDefaultDirectory(object sender, RoutedEventArgs e)
    {
        LoadProfiles(null, new(null, false, null));
    }

    private void ReloadProfiles(object sender, RoutedEventArgs e) =>
        LoadProfiles((ProfileBox.SelectedItem as VersionProfile)?.Id);

    private static string DefaultProfileDirectory => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CubiomesViewer", "Profiles");

    private void LoadProfiles(string? preferredId, ProfileSelection? candidate = null)
    {
        _changingLists = true;
        try
        {
            var source = candidate ?? _selection;
            var catalog = source.SingleFile && source.Path != null
                ? ProfileCatalog.LoadFile(NativeMap.Versions, source.Path)
                : ProfileCatalog.Load(NativeMap.Versions, source.Path ?? DefaultProfileDirectory, createDirectory: source.Path == null);
            if (candidate is { SingleFile: true } && catalog.Diagnostics.Count != 0)
            {
                ShowMessage("配置文件无效", string.Join(Environment.NewLine, catalog.Diagnostics));
                return;
            }
            _selection = source;
            ProfileBox.ItemsSource = catalog.Profiles;
            ProfileBox.SelectedItem = catalog.Profiles.FirstOrDefault(p => p.Id == preferredId)
                ?? catalog.Profiles.FirstOrDefault();
            if (catalog.Diagnostics.Count > 0)
                ShowMessage("部分版本配置未能加载", string.Join(Environment.NewLine, catalog.Diagnostics), InfoBarSeverity.Warning);
            else
                Notice.IsOpen = false;
        }
        catch (Exception ex)
        {
            ShowMessage("版本加载失败", ex.Message);
            MapStatus.Text = "版本加载失败";
            return;
        }
        finally { _changingLists = false; }
        ActivateProfile();
    }

    private void ProfileChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_loaded && !_changingLists) ActivateProfile();
    }

    private void ActivateProfile()
    {
        if (ProfileBox.SelectedItem is not VersionProfile profile) return;
        _changingLists = true;
        try
        {
            var previousDimension = (DimensionBox.SelectedItem as MapChoice)?.Id ?? 0;
            var dimensions = profile.Dimensions.Select(id => new MapChoice(id, id switch
            {
                0 => "主世界", -1 => "下界", 1 => "末地", _ => id.ToString()
            })).ToList();
            DimensionBox.ItemsSource = dimensions;
            DimensionBox.SelectedItem = dimensions.Find(d => d.Id == previousDimension) ?? dimensions.FirstOrDefault();
            _height = profile.DefaultY;
            _scale = profile.DefaultScale;
            YInput.Text = Format(_height);
            ProfileDetails.Text = profile.IsCustom
                ? $"自定义配置 · 生成器 {profile.GeneratorVersion}"
                : $"内置生成器 {profile.GeneratorVersion}";
            ToolTipService.SetToolTip(ProfileDetails, _selection.Path ?? DefaultProfileDirectory);
            UpdateLayers();
            _selection = _selection with { ProfileId = profile.Id };
            SaveSelection();
        }
        catch (Exception ex) { ShowMessage("版本初始化失败", ex.Message); }
        finally { _changingLists = false; }
        ScheduleRender();
    }

    private void SaveSelection()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(SelectionFile)!);
            string temporaryFile = SelectionFile + "." + Guid.NewGuid().ToString("N") + ".tmp";
            File.WriteAllText(temporaryFile, JsonSerializer.Serialize(_selection));
            File.Move(temporaryFile, SelectionFile, true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ShowMessage("无法记住版本选择", ex.Message, InfoBarSeverity.Warning);
        }
    }

    private void DimensionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!_loaded || _changingLists) return;
        _changingLists = true;
        try { UpdateLayers(); }
        catch (Exception ex) { ShowMessage("图层加载失败", ex.Message); }
        finally { _changingLists = false; }
        ScheduleRender();
    }

    private void UpdateLayers()
    {
        if (ProfileBox.SelectedItem is not VersionProfile profile || DimensionBox.SelectedItem is not MapChoice dim) return;
        int previousLayer = (LayerBox.SelectedItem as MapChoice)?.Id ?? 0;
        int previousType = (StructureBox.SelectedItem as MapChoice)?.Id ?? -1;
        int layerCount = profile.SupportsClimate && dim.Id == 0 ? LayerNames.Length : 1;
        var layers = Enumerable.Range(0, layerCount).Select(i => new MapChoice(i, LayerNames[i])).ToArray();
        LayerBox.ItemsSource = layers;
        LayerBox.SelectedItem = layers.FirstOrDefault(x => x.Id == previousLayer) ?? layers[0];
        var types = new List<MapChoice> { new(-1, "关闭") };
        if (profile.EnableStructures)
            types.AddRange(NativeMap.StructureTypes(profile.GeneratorVersion, dim.Id).Select(t => new MapChoice(t.Id, t.Name)));
        StructureBox.ItemsSource = types;
        StructureBox.SelectedItem = types.Find(t => t.Id == previousType) ?? types[0];
        StructureBox.IsEnabled = types.Count > 1;
    }

    private void LayerChanged(object sender, SelectionChangedEventArgs e) => ScheduleRender();
    private void StructureChanged(object sender, SelectionChangedEventArgs e) => ScheduleRender();
    private static string Format(long value) => value.ToString(CultureInfo.InvariantCulture);

    private void ApplySeed(object sender, RoutedEventArgs e)
    {
        string value = SeedInput.Text;
        if (value.Length == 0) _seed = RandomSeed();
        else if (!long.TryParse(value, NumberStyles.Integer, CultureInfo.InvariantCulture, out _seed))
        {
            int hash = 0;
            foreach (char unit in value) hash = unchecked(hash * 31 + unit);
            _seed = hash;
        }
        SeedInput.Text = Format(_seed);
        ScheduleRender();
    }

    private static long RandomSeed() => BitConverter.ToInt64(RandomNumberGenerator.GetBytes(8));

    private void RandomizeSeed(object sender, RoutedEventArgs e)
    {
        _seed = RandomSeed();
        SeedInput.Text = Format(_seed);
        ScheduleRender();
    }

    private void SeedKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key != VirtualKey.Enter) return;
        ApplySeed(sender, e);
        e.Handled = true;
    }

    private void PositionKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key != VirtualKey.Enter) return;
        GoToPosition(sender, e);
        e.Handled = true;
    }

    private void GoToPosition(object sender, RoutedEventArgs e)
    {
        if (!int.TryParse(XInput.Text, out var x) || !int.TryParse(ZInput.Text, out var z) ||
            !int.TryParse(YInput.Text, out var y) || x < -WorldLimit || x > WorldLimit ||
            z < -WorldLimit || z > WorldLimit || y < -2048 || y > 2047)
        {
            ShowMessage("坐标无效", "X 和 Z 应在 ±30,000,000 以内，Y 应在 −2048 至 2047 之间。", InfoBarSeverity.Warning);
            return;
        }
        _height = y;
        MoveCenter(x, z);
    }

    private void GoToOrigin(object sender, RoutedEventArgs e) => MoveCenter(0, 0);

    private void ApplySeedAndCenter(long seed, int x, int z)
    {
        _seed = seed;
        SeedInput.Text = Format(seed);
        MoveCenter(x, z);
    }

    private void MoveCenter(int x, int z)
    {
        _centerX = Math.Clamp(x, -WorldLimit, WorldLimit);
        _centerZ = Math.Clamp(z, -WorldLimit, WorldLimit);
        XInput.Text = Format(_centerX);
        ZInput.Text = Format(_centerZ);
        ScheduleRender();
    }

    private void MapSizeChanged(object sender, SizeChangedEventArgs e)
    {
        MapArea.Clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };
        ScheduleRender();
    }

    private NativeMapRequest? CurrentRequest()
    {
        if (ProfileBox.SelectedItem is not VersionProfile p || DimensionBox.SelectedItem is not MapChoice dim ||
            LayerBox.SelectedItem is not MapChoice layer || Viewport.ActualWidth < 1 || Viewport.ActualHeight < 1) return null;
        // Limit the raster while keeping square samples on large monitors.
        double reduction = Math.Max(1, Math.Max(Viewport.ActualWidth, Viewport.ActualHeight) / 1024);
        int width = Math.Max(1, (int)Math.Round(Viewport.ActualWidth / reduction));
        int height = Math.Max(1, (int)Math.Round(Viewport.ActualHeight / reduction));
        int x = (int)Math.Floor((double)_centerX / _scale - width / 2.0) * _scale;
        int z = (int)Math.Floor((double)_centerZ / _scale - height / 2.0) * _scale;
        // The native generator validates the full rectangle, including its final block.
        int minCell = (int)Math.Ceiling((double)-WorldLimit / _scale);
        int maxEdge = (WorldLimit + 1) / _scale;
        x = Math.Clamp(x, minCell * _scale, (maxEdge - width) * _scale);
        z = Math.Clamp(z, minCell * _scale, (maxEdge - height) * _scale);
        return new NativeMapRequest(p.GeneratorVersion, _seed, dim.Id, layer.Id, x, z, _height,
            _scale, width, height, p.LargeBiomes, p.BiomeOverrides, p.EnableStructures, p.NoiseParameters, p.BiomeTable);
    }

    private async void ScheduleRender()
    {
        if (!_loaded || _changingLists || _closed || CurrentRequest() is not { } request) return;
        var profile = (VersionProfile)ProfileBox.SelectedItem;
        var layer = (MapChoice)LayerBox.SelectedItem;
        var dimension = (MapChoice)DimensionBox.SelectedItem;
        var structure = (MapChoice?)StructureBox.SelectedItem;
        _renderCancellation?.Cancel();
        using var cancellation = new CancellationTokenSource();
        _renderCancellation = cancellation;
        var token = cancellation.Token;
        RenderProgress.Visibility = Visibility.Visible;
        PointPanel.Visibility = Visibility.Collapsed;
        ++_sampleSequence;
        ZoomInButton.IsEnabled = _scale > Scales[0];
        ZoomOutButton.IsEnabled = _scale < Scales[^1];
        try
        {
            await Task.Delay(90, token);
            await _renderLock.WaitAsync(token);
            byte[] pixels;
            IReadOnlyList<MapStructure> markers = Array.Empty<MapStructure>();
            string? structureError = null;
            try
            {
                pixels = await Task.Run(() => NativeMap.Render(request), token);
                token.ThrowIfCancellationRequested();
                if (structure is { Id: >= 0 })
                {
                    try { markers = await Task.Run(() => NativeMap.FindStructures(request, structure.Id), token); }
                    catch (Exception ex) when (ex is not OperationCanceledException) { structureError = ex.Message; }
                }
            }
            finally { _renderLock.Release(); }
            token.ThrowIfCancellationRequested();
            var bitmap = new WriteableBitmap(request.Width, request.Height);
            using (var output = bitmap.PixelBuffer.AsStream()) output.Write(pixels, 0, pixels.Length);
            bitmap.Invalidate();
            MapImage.Source = bitmap;
            MapTranslation.X = MapTranslation.Y = 0;
            DisplayedRequest = request;
            DisplayedPixels = pixels;
            DisplayedVersion = profile.DisplayName;
            _markers = markers;
            DrawMarkers(request);
            AnalysisButton.IsEnabled = ExportButton.IsEnabled = true;
            string count = structure is { Id: >= 0 } && structureError == null ? $"  ·  {structure.Name} {markers.Count} 处" : "";
            MapStatus.Text = $"{profile.DisplayName}  ·  {dimension.Name} / {layer.Name}  ·  Y {request.Y}  ·  {request.Scale} 方块/采样{count}";
            if (structureError != null) ShowMessage("结构查询失败", structureError, InfoBarSeverity.Warning);
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception ex)
        {
            if (!token.IsCancellationRequested)
            {
                ShowMessage("地图生成失败", ex.Message);
                MapStatus.Text = "地图生成失败";
                MapImage.Source = null;
                StructureOverlay.Children.Clear();
                DisplayedRequest = null;
                DisplayedPixels = null;
                DisplayedVersion = null;
                AnalysisButton.IsEnabled = ExportButton.IsEnabled = false;
            }
        }
        finally
        {
            if (ReferenceEquals(_renderCancellation, cancellation))
            {
                _renderCancellation = null;
                if (!_closed) RenderProgress.Visibility = Visibility.Collapsed;
            }
        }
    }

    private void DrawMarkers(NativeMapRequest request)
    {
        StructureOverlay.Children.Clear();
        if (_markers.Count == 0) return;
        var symbols = new GeometryGroup();
        double sx = Viewport.ActualWidth / (request.Width * request.Scale);
        double sz = Viewport.ActualHeight / (request.Height * request.Scale);
        foreach (var marker in _markers)
        {
            symbols.Children.Add(new EllipseGeometry
            {
                Center = new Point((marker.X - request.X) * sx, (marker.Z - request.Z) * sz),
                RadiusX = 3, RadiusY = 3
            });
        }
        StructureOverlay.Children.Add(new Microsoft.UI.Xaml.Shapes.Path
        {
            Data = symbols, Fill = new SolidColorBrush(Colors.Gold), Stroke = new SolidColorBrush(Colors.Black), StrokeThickness = 1
        });
    }

    private void ZoomOut(object sender, RoutedEventArgs e) => Zoom(1, null);
    private void ZoomIn(object sender, RoutedEventArgs e) => Zoom(-1, null);

    private void Zoom(int direction, Point? anchor)
    {
        int index = Array.IndexOf(Scales, _scale);
        int next = Math.Clamp(index + direction, 0, Scales.Length - 1);
        if (next == index || CurrentRequest() is not { } current) return;
        _scale = Scales[next];
        if (anchor is Point point)
        {
            double fx = point.X / Viewport.ActualWidth, fz = point.Y / Viewport.ActualHeight;
            int x = (int)Math.Round(current.X + fx * current.Width * current.Scale - (fx - 0.5) * current.Width * _scale);
            int z = (int)Math.Round(current.Z + fz * current.Height * current.Scale - (fz - 0.5) * current.Height * _scale);
            MoveCenter(x, z);
        }
        else ScheduleRender();
    }

    private void MapWheel(object sender, PointerRoutedEventArgs e)
    {
        var point = e.GetCurrentPoint(Viewport);
        if (point.Properties.MouseWheelDelta == 0 || point.Properties.IsHorizontalMouseWheel) return;
        Zoom(-Math.Sign(point.Properties.MouseWheelDelta), point.Position);
        e.Handled = true;
    }

    private void MapPressed(object sender, PointerRoutedEventArgs e)
    {
        var point = e.GetCurrentPoint(Viewport);
        if (DisplayedRequest == null || _pointerId != null || !point.Properties.IsLeftButtonPressed) return;
        if (!Viewport.CapturePointer(e.Pointer)) return;
        _pointerId = e.Pointer.PointerId;
        _pointerStart = point.Position;
        _gestureRequest = DisplayedRequest;
        _dragged = false;
        e.Handled = true;
    }

    private void MapMoved(object sender, PointerRoutedEventArgs e)
    {
        if (_pointerId != e.Pointer.PointerId) return;
        var point = e.GetCurrentPoint(Viewport).Position;
        double dx = point.X - _pointerStart.X, dz = point.Y - _pointerStart.Y;
        if (Math.Abs(dx) + Math.Abs(dz) > 4) _dragged = true;
        if (_dragged)
        {
            MapTranslation.X = dx;
            MapTranslation.Y = dz;
        }
        e.Handled = true;
    }

    private void MapReleased(object sender, PointerRoutedEventArgs e)
    {
        if (_pointerId != e.Pointer.PointerId || _gestureRequest is not { } frame) return;
        var point = e.GetCurrentPoint(Viewport).Position;
        _pointerId = null;
        _gestureRequest = null;
        Viewport.ReleasePointerCapture(e.Pointer);
        if (!ReferenceEquals(frame, DisplayedRequest))
        {
            MapTranslation.X = MapTranslation.Y = 0;
            return;
        }
        if (_dragged)
        {
            var dx = (point.X - _pointerStart.X) / Viewport.ActualWidth;
            var dz = (point.Y - _pointerStart.Y) / Viewport.ActualHeight;
            MoveCenter((int)Math.Round(frame.X + (0.5 - dx) * frame.Width * frame.Scale),
                       (int)Math.Round(frame.Z + (0.5 - dz) * frame.Height * frame.Scale));
        }
        else InspectPoint(frame, point);
        e.Handled = true;
    }

    private void MapCancelled(object sender, PointerRoutedEventArgs e) => CancelGesture(e);
    private void MapCaptureLost(object sender, PointerRoutedEventArgs e) => CancelGesture(e);

    private void CancelGesture(PointerRoutedEventArgs e)
    {
        if (_pointerId != e.Pointer.PointerId) return;
        _pointerId = null;
        _gestureRequest = null;
        MapTranslation.X = MapTranslation.Y = 0;
    }

    private async void InspectPoint(NativeMapRequest frame, Point point)
    {
        double blocksPerX = frame.Width * frame.Scale / Viewport.ActualWidth;
        double blocksPerZ = frame.Height * frame.Scale / Viewport.ActualHeight;
        int x = frame.X + Math.Clamp((int)Math.Floor(point.X * blocksPerX), 0, frame.Width * frame.Scale - 1);
        int z = frame.Z + Math.Clamp((int)Math.Floor(point.Y * blocksPerZ), 0, frame.Height * frame.Scale - 1);
        int sequence = ++_sampleSequence;
        try
        {
            string value = await Task.Run(() => NativeMap.Sample(frame, x, z));
            if (_closed || sequence != _sampleSequence || !ReferenceEquals(frame, DisplayedRequest)) return;
            var nearest = _markers.FirstOrDefault(m => Math.Abs(m.X - x) <= blocksPerX * 5 && Math.Abs(m.Z - z) <= blocksPerZ * 5);
            string marker = nearest == null ? "" : $"  ·  {nearest.Name} ({nearest.X}, {nearest.Z})";
            PointStatus.Text = $"X {x}   Y {frame.Y}   Z {z}  ·  {value}{marker}";
            PointPanel.Visibility = Visibility.Visible;
        }
        catch (Exception ex)
        {
            if (!_closed && sequence == _sampleSequence) ShowMessage("采样失败", ex.Message);
        }
    }

    private void ShowMessage(string title, string message, InfoBarSeverity severity = InfoBarSeverity.Error)
    {
        Notice.Severity = severity;
        Notice.Title = title;
        Notice.Message = message;
        Notice.IsOpen = true;
    }
}
