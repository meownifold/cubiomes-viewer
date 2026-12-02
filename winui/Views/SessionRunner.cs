using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO;
using System.Text.RegularExpressions;

namespace CubiomesViewer.WinUI;

internal static class SessionRunner
{
    private static readonly ConcurrentDictionary<string, byte> ActiveSessions = new(StringComparer.OrdinalIgnoreCase);

    internal static async Task EditAsync(string engine, string session)
    {
        session = Path.GetFullPath(session);
        if (!ActiveSessions.TryAdd(session, 0)) throw new IOException("此会话已在当前查看器中打开。");
        try
        {
            var settings = new ProcessStartInfo(Path.GetFullPath(engine))
            {
                WorkingDirectory = Path.GetDirectoryName(session)!,
                UseShellExecute = false
            };
            settings.ArgumentList.Add("--session");
            settings.ArgumentList.Add(session);
            using var editor = Process.Start(settings) ?? throw new IOException("无法启动 Qt 编辑器。");
            await editor.WaitForExitAsync().ConfigureAwait(false);
            if (editor.ExitCode != 0) throw new IOException($"Qt 编辑器异常退出（{editor.ExitCode}）。");
        }
        finally { ActiveSessions.TryRemove(session, out _); }
    }

    internal static string? DiscoverEngine(string baseDirectory)
    {
        string[] names = { "cubiomes-viewer.exe", "cubiomes-viewer-26.3.exe" };
        IEnumerable<string> Candidates(string directory) => names.Select(n => Path.Combine(directory, n));
        foreach (var candidate in Candidates(baseDirectory))
            if (File.Exists(candidate)) return candidate;
        for (var dir = new DirectoryInfo(baseDirectory); dir != null; dir = dir.Parent)
        {
            if (!File.Exists(Path.Combine(dir.FullName, "cubiomes-viewer.pro"))) continue;
            return Candidates(Path.Combine(dir.FullName, "build", "release")).FirstOrDefault(File.Exists);
        }
        return null;
    }

    internal static async Task<string> RunAsync(string engine, string session, string destination,
        IProgress<string> log, CancellationToken token)
    {
        engine = Path.GetFullPath(engine);
        session = Path.GetFullPath(session);
        destination = Path.GetFullPath(destination);
        if (!File.Exists(engine) || !File.Exists(session))
            throw new FileNotFoundException("搜索引擎或输入会话已移动。");
        if (destination.Equals(session, StringComparison.OrdinalIgnoreCase) ||
            destination.Equals(engine, StringComparison.OrdinalIgnoreCase))
            throw new IOException("请为搜索结果选择单独的文件。");

        // The Qt backend truncates --out before it validates all search parameters.
        // Publish its staged result only after verifying the session header.
        var staged = Path.Combine(Path.GetDirectoryName(destination)!, $".cubiomes-{Guid.NewGuid():N}.tmp");
        if (!ActiveSessions.TryAdd(session, 0)) throw new IOException("请先在 Qt 编辑器中保存并关闭此会话。");
        bool preserveStaged = false;
        try
        {
            var settings = new ProcessStartInfo(engine)
            {
                WorkingDirectory = Path.GetDirectoryName(session)!,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardInput = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true
            };
            foreach (var argument in new[] { "--nogui", "--session", session, "--out", staged })
                settings.ArgumentList.Add(argument);
            token.ThrowIfCancellationRequested();
            using var process = Process.Start(settings) ?? throw new InvalidOperationException("无法启动 Qt 搜索引擎。");
            using var registration = token.Register(() =>
            {
                try { process.Kill(entireProcessTree: true); }
                catch (InvalidOperationException) { } // Already exited normally.
            });
            bool done = false;
            string? problem = null;
            async Task Read(StreamReader reader, bool isError)
            {
                while (await reader.ReadLineAsync().ConfigureAwait(false) is { } raw)
                {
                    string line = Regex.Replace(raw, @"\x1B\[[0-9;]*[A-Za-z]", "").Trim();
                    if (line.Length == 0 || line.StartsWith('[')) continue;
                    if (!isError && line.EndsWith("anyway?", StringComparison.OrdinalIgnoreCase))
                    {
                        // Qt's session parser asks Yes [1], Abort [2] on unknown or invalid conditions.
                        await process.StandardInput.WriteLineAsync("2").ConfigureAwait(false);
                        await process.StandardInput.FlushAsync().ConfigureAwait(false);
                    }
                    if (!isError && line == "Search done!") done = true;
                    if (isError || line == "Search parameters invalid or incomplete.") problem = line;
                    if (!char.IsDigit(line[0]) || line.Contains(':')) log.Report(line);
                }
            }
            await Task.WhenAll(Read(process.StandardOutput, false), Read(process.StandardError, true),
                process.WaitForExitAsync()).ConfigureAwait(false);
            bool hasHeader = File.Exists(staged) && File.ReadLines(staged).FirstOrDefault()?.StartsWith("#Version:", StringComparison.Ordinal) == true;
            if (token.IsCancellationRequested && !hasHeader) return "搜索已停止，尚无可保存的进度。";
            if (!token.IsCancellationRequested && (process.ExitCode != 0 || !done || !hasHeader))
                throw new InvalidDataException(problem ?? $"引擎未确认搜索完成或未生成有效的结果文件（退出码 {process.ExitCode}）。");
            try { File.Move(staged, destination, true); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                preserveStaged = true;
                throw new IOException($"无法保存到所选路径。结果保存在 {staged}。", ex);
            }
            return token.IsCancellationRequested
                ? $"搜索已停止。可用结果和最近保存的进度已写入 {destination}。"
                : $"搜索完成，结果已保存到 {destination}。";
        }
        finally
        {
            ActiveSessions.TryRemove(session, out _);
            if (!preserveStaged && File.Exists(staged)) File.Delete(staged);
        }
    }
}
