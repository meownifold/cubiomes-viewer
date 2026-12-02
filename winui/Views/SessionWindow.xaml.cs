using Microsoft.UI.Xaml;
using System.IO;
using Windows.Graphics;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace CubiomesViewer.WinUI;

public sealed partial class SessionWindow : Window
{
    private CancellationTokenSource? _search;
    private bool _closeAfterSearch;
    private bool _editing, _closed;
    private readonly Queue<string> _messages = new();

    public SessionWindow()
    {
        InitializeComponent();
        AppWindow.Resize(new SizeInt32(740, 670));
        EnginePath.Text = SessionRunner.DiscoverEngine(AppContext.BaseDirectory) ?? "";
        StateText.Text = EnginePath.Text.Length == 0 ? "请选择支持 --nogui 的 Cubiomes Viewer 可执行文件。" : "选择会话文件和结果文件即可开始。";
        UpdateControls();
        Closed += (_, _) =>
        {
            _closed = true;
            _search?.Cancel();
        };
        AppWindow.Closing += (_, args) =>
        {
            if (_search == null) return;
            args.Cancel = true;
            _closeAfterSearch = true;
            _search.Cancel();
        };
    }

    private async void EditSession(object sender, RoutedEventArgs e)
    {
        if (_search != null || _editing) return;
        _editing = true;
        UpdateControls();
        try
        {
            if (SessionPath.Text.Length == 0)
            {
                var picker = new FileSavePicker { SuggestedFileName = "search-conditions" };
                picker.FileTypeChoices.Add("Qt 搜索会话", new List<string> { ".session", ".txt" });
                InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
                if (await picker.PickSaveFileAsync() is not { } file) return;
                SessionPath.Text = file.Path;
                // A valid header lets Qt open a newly created empty session without a parse prompt.
                using var stream = new FileStream(file.Path, FileMode.OpenOrCreate, FileAccess.Write, FileShare.Read);
                if (stream.Length == 0) stream.Write("#Version:  2.0.0\n"u8);
            }
            StateText.Text = $"请在 Qt 中编辑条件树或 Lua 条件，保存到 {SessionPath.Text} 并关闭编辑器。若已关闭 Qt 的“恢复会话”设置，请先在 Qt 中打开该文件。";
            await SessionRunner.EditAsync(EnginePath.Text, SessionPath.Text);
            if (!_closed) StateText.Text = "Qt 编辑器已关闭。请选好结果文件后开始搜索。";
        }
        catch (Exception ex) { if (!_closed) StateText.Text = ex.Message; }
        finally
        {
            _editing = false;
            if (!_closed) UpdateControls();
        }
    }

    private async Task<string?> OpenFile(string filter)
    {
        var picker = new FileOpenPicker();
        picker.FileTypeFilter.Add(filter);
        InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
        return (await picker.PickSingleFileAsync())?.Path;
    }

    private async void PickEngine(object sender, RoutedEventArgs e)
    {
        try { EnginePath.Text = await OpenFile(".exe") ?? EnginePath.Text; }
        catch (Exception ex) { StateText.Text = ex.Message; }
        UpdateControls();
    }

    private async void PickSession(object sender, RoutedEventArgs e)
    {
        try { SessionPath.Text = await OpenFile("*") ?? SessionPath.Text; }
        catch (Exception ex) { StateText.Text = ex.Message; }
        UpdateControls();
    }

    private async void PickResults(object sender, RoutedEventArgs e)
    {
        try
        {
            var picker = new FileSavePicker { SuggestedFileName = "matching-seeds" };
            picker.FileTypeChoices.Add("搜索结果", new List<string> { ".txt" });
            InitializeWithWindow.Initialize(picker, WindowNative.GetWindowHandle(this));
            if (await picker.PickSaveFileAsync() is { } file) ResultsPath.Text = file.Path;
        }
        catch (Exception ex) { StateText.Text = ex.Message; }
        UpdateControls();
    }

    private async void Start(object sender, RoutedEventArgs e)
    {
        if (_search != null) return;
        using var cancel = new CancellationTokenSource();
        _search = cancel;
        _messages.Clear();
        EngineLog.Text = "";
        StateText.Text = "正在运行搜索会话…";
        UpdateControls();
        var log = new Progress<string>(line =>
        {
            if (_search != cancel) return;
            if (_messages.Count >= 8) _messages.Dequeue();
            _messages.Enqueue(line);
            EngineLog.Text = string.Join(Environment.NewLine, _messages);
        });
        try
        {
            string status = await SessionRunner.RunAsync(EnginePath.Text, SessionPath.Text, ResultsPath.Text, log, cancel.Token);
            if (!_closed) StateText.Text = status;
        }
        catch (Exception ex) { if (!_closed) StateText.Text = $"搜索失败。{ex.Message}"; }
        finally
        {
            _search = null;
            if (!_closed)
            {
                UpdateControls();
                if (_closeAfterSearch) Close();
            }
        }
    }

    private void Stop(object sender, RoutedEventArgs e)
    {
        StopButton.IsEnabled = false;
        StateText.Text = "正在停止搜索…";
        _search?.Cancel();
    }

    private void UpdateControls()
    {
        bool busy = _search != null;
        FileOptions.IsEnabled = !busy && !_editing;
        EditButton.IsEnabled = !busy && !_editing && File.Exists(EnginePath.Text);
        StartButton.IsEnabled = !busy && !_editing && File.Exists(EnginePath.Text) && File.Exists(SessionPath.Text) && ResultsPath.Text.Length > 0;
        StopButton.IsEnabled = busy;
        Busy.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
    }
}
