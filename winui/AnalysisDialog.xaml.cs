using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using System.Diagnostics;

namespace CubiomesViewer.WinUI;

public sealed partial class AnalysisDialog : ContentDialog
{
    private sealed record Choice(int Id, string Name)
    {
        public override string ToString() => Name;
    }
    internal sealed record Result(string Text, long Seed, int X, int Z, bool CanNavigate)
    {
        public override string ToString() => Text;
    }
    private const int MaxResults = 500;
    private readonly NativeMapRequest frame;
    private readonly Choice[] biomeChoices;
    private readonly IReadOnlyList<StructureType> structureChoices;
    private readonly Dictionary<int, int> canonicalIds;
    private IReadOnlyList<Result> resultRows = Array.Empty<Result>();
    private CancellationTokenSource? work;
    private int[]? biomeMap;
    private bool closed;
    internal Result? Selection => Results.SelectedIndex >= 0 && Results.SelectedIndex < resultRows.Count
        ? resultRows[Results.SelectedIndex] : null;

    internal AnalysisDialog(NativeMapRequest frame, string version)
    {
        this.frame = frame;
        InitializeComponent();
        MapSummary.Text = $"{version}  ·  种子 {frame.Seed}  ·  Y {frame.Y}  ·  {frame.Scale} 方块/采样";
        SearchX.Text = (frame.X + frame.Width / 2 * frame.Scale).ToString();
        SearchZ.Text = (frame.Z + frame.Height / 2 * frame.Scale).ToString();
        FirstSeed.Text = frame.Seed.ToString();
        var customCount = frame.HasRules ? frame.BiomeOverrides!.Count : 0;
        var names = Enumerable.Range(0, 256 + customCount)
            .Where(id => NativeMap.HasBiome(frame, id))
            .Select(id => new Choice(id, NativeMap.BiomeName(frame, id)))
            .GroupBy(item => item.Name.Contains(':') ? item.Name : "minecraft:" + item.Name).ToList();
        canonicalIds = names.SelectMany(group => group.Select(item => (item.Id, Canonical: group.First().Id)))
            .ToDictionary(item => item.Id, item => item.Canonical);
        biomeChoices = names.Select(group => group.First()).OrderBy(item => item.Name, StringComparer.Ordinal).ToArray();
        Biome.ItemsSource = biomeChoices.Select(item => item.Name).ToArray();
        if (biomeChoices.Length > 0) Biome.SelectedIndex = Math.Max(0, Array.FindIndex(biomeChoices, item => item.Name == "plains"));
        structureChoices = frame.StructuresEnabled ? NativeMap.StructureTypes(frame.Generator, frame.Dimension) : Array.Empty<StructureType>();
        Structure.ItemsSource = structureChoices.Select(item => item.Name).ToArray();
        if (Structure.Items.Count != 0) Structure.SelectedIndex = 0;
    }

    private async void StartAnalysis(object sender, RoutedEventArgs e) => await Calculate();
    private async void RunClick(object sender, RoutedEventArgs e) => await Calculate();
    private void CancelClick(object sender, RoutedEventArgs e) => work?.Cancel();
    private void StopWork(ContentDialog sender, ContentDialogClosedEventArgs args) { closed = true; work?.Cancel(); }
    private void SelectResult(object sender, SelectionChangedEventArgs e) => IsPrimaryButtonEnabled = Selection?.CanNavigate == true;

    private void ModeChanged(object sender, SelectionChangedEventArgs e)
    {
        if (SeedOptions == null) return;
        int mode = Mode.SelectedIndex;
        SeedOptions.Visibility = mode == 2 ? Visibility.Visible : Visibility.Collapsed;
        Biome.Visibility = mode is 1 or 2 ? Visibility.Visible : Visibility.Collapsed;
        Structure.Visibility = mode == 3 ? Visibility.Visible : Visibility.Collapsed;
        Status.Text = mode == 3 && !frame.StructuresEnabled ? "此版本配置未启用结构定位。" : "";
        RunButton.IsEnabled = mode != 3 || Structure.SelectedItem != null;
        Results.ItemsSource = null;
        IsPrimaryButtonEnabled = false;
    }

    private async Task Calculate()
    {
        if (work != null || closed) return;
        int mode = Mode.SelectedIndex;
        int id = Biome.SelectedIndex >= 0 ? biomeChoices[Biome.SelectedIndex].Id : -1;
        int type = Structure.SelectedIndex >= 0 ? structureChoices[Structure.SelectedIndex].Id : -1;
        int x = 0, z = 0, count = 0;
        long start = 0;
        if (mode == 2 && (!int.TryParse(SearchX.Text, out x) || !int.TryParse(SearchZ.Text, out z) ||
            Math.Abs((long)x) > 30_000_000 || Math.Abs((long)z) > 30_000_000 ||
            !long.TryParse(FirstSeed.Text, out start) || !int.TryParse(SeedCount.Text, out count) ||
            count < 1 || count > 1_000_000 || start > long.MaxValue - (count - 1L)))
        {
            Status.Text = "请输入有效的世界坐标和 64 位种子。每次可检查 1 至 1,000,000 个连续种子。";
            return;
        }
        using var cts = new CancellationTokenSource();
        work = cts;
        SetInputsEnabled(false);
        CancelButton.Visibility = Working.Visibility = Visibility.Visible;
        Status.Text = "正在计算…";
        Results.ItemsSource = null;
        var progress = new Progress<int>(tested =>
        {
            if (!closed && ReferenceEquals(work, cts))
                Status.Text = $"已检查 {tested:N0} / {count:N0} 个种子…";
        });
        try
        {
            var output = await Task.Run(() => Compute(mode, id, type, x, z, start, count, cts.Token, progress), cts.Token);
            if (closed) return;
            if (mode != 2) cts.Token.ThrowIfCancellationRequested();
            resultRows = output.Rows;
            Results.ItemsSource = resultRows.Select(row => row.Text).ToArray();
            Status.Text = output.Summary;
        }
        catch (OperationCanceledException) { if (!closed) Status.Text = "已停止。"; }
        catch (Exception ex) { if (!closed) Status.Text = ex.Message; }
        finally
        {
            work = null;
            if (!closed)
            {
                SetInputsEnabled(true);
                CancelButton.Visibility = Working.Visibility = Visibility.Collapsed;
            }
        }
    }

    private void SetInputsEnabled(bool enabled)
    {
        Mode.IsEnabled = RunButton.IsEnabled = Biome.IsEnabled = Structure.IsEnabled = enabled;
        SearchX.IsEnabled = SearchZ.IsEnabled = FirstSeed.IsEnabled = SeedCount.IsEnabled = enabled;
    }

    private (List<Result> Rows, string Summary) Compute(int mode, int id, int type, int x, int z,
        long start, int count, CancellationToken token, IProgress<int> progress)
    {
        var rows = new List<Result>();
        if (mode == 3)
        {
            var structures = NativeMap.FindStructures(frame, type);
            foreach (var s in structures)
                rows.Add(new($"{s.Name}  ·  X {s.X}, Z {s.Z}", frame.Seed, s.X, s.Z, true));
            return (rows, $"找到 {rows.Count:N0} 处结构。");
        }
        if (mode == 2)
        {
            int tested = 0;
            var timer = Stopwatch.StartNew();
            while (tested < count && rows.Count < MaxResults && !token.IsCancellationRequested)
            {
                long seed = start + tested++;
                int found = NativeMap.BiomeAt(frame with { Seed = seed }, x, z);
                if (canonicalIds.GetValueOrDefault(found, found) == id)
                    rows.Add(new($"{seed}", seed, x, z, true));
                if (timer.ElapsedMilliseconds >= 250)
                {
                    progress.Report(tested);
                    timer.Restart();
                }
            }
            string stopped = token.IsCancellationRequested ? "已停止。" : "";
            return (rows, $"{stopped}已检查 {tested:N0} 个种子，找到 {rows.Count:N0} 个匹配。每次最多返回 {MaxResults} 个。");
        }
        biomeMap ??= NativeMap.Biomes(frame);
        token.ThrowIfCancellationRequested();
        if (mode == 0)
        {
            var counts = new Dictionary<int, int>();
            foreach (int biome in biomeMap)
            {
                int key = canonicalIds.GetValueOrDefault(biome, biome);
                counts[key] = counts.GetValueOrDefault(key) + 1;
            }
            foreach (var group in counts.OrderByDescending(g => g.Value))
                rows.Add(new($"{NativeMap.BiomeName(frame, group.Key)}  ·  {group.Value:N0}  ({(double)group.Value / biomeMap.Length:P1})",
                    frame.Seed, 0, 0, false));
            return (rows, $"{biomeMap.Length:N0} 个采样点，{rows.Count} 种生物群系。");
        }
        int hits = 0;
        for (int index = 0; index < biomeMap.Length; index++)
        {
            if ((index & 4095) == 0) token.ThrowIfCancellationRequested();
            if (canonicalIds.GetValueOrDefault(biomeMap[index], biomeMap[index]) != id) continue;
            hits++;
            if (rows.Count >= MaxResults) continue;
            int px = frame.X + index % frame.Width * frame.Scale;
            int pz = frame.Z + index / frame.Width * frame.Scale;
            rows.Add(new($"X {px}, Z {pz}", frame.Seed, px, pz, true));
        }
        return (rows, $"按当前地图比例找到 {hits:N0} 个匹配采样点，列出 {rows.Count:N0} 个。");
    }
}
