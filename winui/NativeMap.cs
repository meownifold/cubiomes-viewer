using System.Globalization;
using System.Runtime.InteropServices;
using CubiomesViewer.WinUI.Profiles;

namespace CubiomesViewer.WinUI;

internal sealed record NativeMapRequest(string Generator, long Seed, int Dimension, int Layer,
    int X, int Z, int Y, int Scale, int Width, int Height, bool Large = false,
    IReadOnlyList<BiomeOverride>? BiomeOverrides = null, bool StructuresEnabled = true,
    IReadOnlyList<NoiseParameter>? NoiseParameters = null, ClimateBiomeTable? BiomeTable = null)
{
    internal int Engine => NativeMap.EngineId(Generator);
    internal int LargeFlag => Large ? 1 : 0;
    internal bool HasRules => Dimension == 0 && BiomeOverrides is { Count: > 0 };
    internal bool HasNoise => Dimension == 0 && NoiseParameters is { Count: > 0 };
    internal bool HasTable => Dimension == 0 && BiomeTable != null;
}

internal sealed record MapStructure(string Name, int X, int Z);
internal sealed record StructureType(int Id, string Name);

internal static class NativeMap
{
    private const string Dll = "CubiomesNative";
    private const CallingConvention Abi = CallingConvention.Cdecl;

    [StructLayout(LayoutKind.Sequential)]
    private struct Position { public int X, Z; }

    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_version_count();
    [DllImport(Dll, CallingConvention = Abi)] private static extern IntPtr cv_version_name(int version);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_render(int version, long seed, int dim, int large, int layer, int scale, int cellX, int cellZ, int y, int width, int height, [Out] byte[] pixels, int bytes);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_biomes(int version, long seed, int dim, int large, int scale, int cellX, int cellZ, int y, int width, int height, [Out] int[] ids, int count);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_biomes_with_rules(int version, long seed, int large, int scale, int cellX, int cellZ, int y, int width, int height, int[] bounds, int ruleCount, [Out] int[] ids, int count);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_biome_at(int version, long seed, int dim, int large, int x, int y, int z);
    [DllImport(Dll, CallingConvention = Abi)] private static extern IntPtr cv_biome_name(int version, int id);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_biome_color(int id);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_climate_at(int version, long seed, int large, int layer, int x, int y, int z, out int value);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_biome_available(int version, int dim, int id);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_climate_extreme(int version, int layer, int max);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_configured_values(int version, long seed, int large, int layer, int scale, int cellX, int cellZ, int y, int width, int height,
        int[] channels, int[] firstOctaves, int[] lengths, double[] amplitudes, ulong[] salts, int noiseCount,
        int[] bounds, int ruleCount, [Out] int[] values, int capacity,
        int order, int[] steps, int stepCount, int[] parameters, int paramCount, ulong[] nodes, int nodeCount);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_structure_type_count();
    [DllImport(Dll, CallingConvention = Abi)] private static extern IntPtr cv_structure_name(int version, int dim, int type);
    [DllImport(Dll, CallingConvention = Abi)] private static extern int cv_structures(int version, long seed, int dim, int large, int type, int minX, int minZ, int maxX, int maxZ, [Out] Position[] positions, int capacity);

    internal static IReadOnlyList<string> Versions { get; } = Enumerable.Range(1, cv_version_count())
        .Select(i => Marshal.PtrToStringUTF8(cv_version_name(i)) ?? throw new InvalidDataException($"生成器 {i} 缺少版本名。")).ToArray();
    private static readonly Dictionary<string, int> Engines = Versions.Select((name, i) => (name, id: i + 1)).ToDictionary(x => x.name, x => x.id);
    private static readonly int[] Palette = Enumerable.Range(0, 256).Select(cv_biome_color).ToArray();
    internal static int EngineId(string name) => Engines.TryGetValue(name, out int id) ? id : throw new ArgumentException($"未知生成器 {name}");

    private static int Cell(int block, int scale) => (int)Math.Floor((double)block / scale);

    private static int PixelCount(NativeMapRequest r)
    {
        if (r.Width is < 1 or > 2048 || r.Height is < 1 or > 2048 || r.Scale is not (1 or 4 or 16 or 64 or 256))
            throw new ArgumentOutOfRangeException(nameof(r), "地图尺寸或比例超出支持范围。");
        return checked(r.Width * r.Height);
    }

    internal static byte[] Render(NativeMapRequest r)
    {
        var pixels = new byte[4 * PixelCount(r)];
        if (r.HasNoise && r.Layer != 0)
        {
            int[] values = ConfiguredValues(r, r.Layer);
            int min = cv_climate_extreme(r.Engine, r.Layer, 0), max = cv_climate_extreme(r.Engine, r.Layer, 1);
            for (int i = 0; i < values.Length; i++)
            {
                byte gray = (byte)(255 * Math.Clamp((values[i] - (double)min) / (max - min), 0, 1));
                pixels[4 * i] = pixels[4 * i + 1] = pixels[4 * i + 2] = gray;
                pixels[4 * i + 3] = 255;
            }
        }
        else if (r.Layer == 0 && (r.HasRules || r.HasNoise || r.HasTable))
        {
            int[] colors = Palette.Concat((r.BiomeOverrides ?? Array.Empty<BiomeOverride>()).Select(rule => rule.Rgb)).ToArray();
            if (r.HasTable)
                foreach (var entry in r.BiomeTable!.Biomes) colors[entry.Key] = entry.Value.Rgb;
            var ids = Biomes(r);
            for (int i = 0; i < ids.Length; i++)
            {
                int color = colors[ids[i]];
                pixels[4 * i] = (byte)color;
                pixels[4 * i + 1] = (byte)(color >> 8);
                pixels[4 * i + 2] = (byte)(color >> 16);
                pixels[4 * i + 3] = 255;
            }
        }
        else
        {
            Check(cv_render(r.Engine, r.Seed, r.Dimension, r.LargeFlag, r.Layer, r.Scale,
                Cell(r.X, r.Scale), Cell(r.Z, r.Scale), r.Y, r.Width, r.Height, pixels, pixels.Length));
        }
        return pixels;
    }

    internal static int[] Biomes(NativeMapRequest r)
    {
        if (r.HasNoise || r.HasTable) return ConfiguredValues(r, 0);
        var ids = new int[PixelCount(r)];
        int x = Cell(r.X, r.Scale), z = Cell(r.Z, r.Scale);
        if (r.HasRules)
        {
            var rules = r.BiomeOverrides!;
            Check(cv_biomes_with_rules(r.Engine, r.Seed, r.LargeFlag, r.Scale, x, z, r.Y,
                r.Width, r.Height, rules.SelectMany(rule => rule.Bounds).ToArray(), rules.Count, ids, ids.Length));
        }
        else
        {
            Check(cv_biomes(r.Engine, r.Seed, r.Dimension, r.LargeFlag, r.Scale, x, z, r.Y,
                r.Width, r.Height, ids, ids.Length));
        }
        return ids;
    }

    private static int[] ConfiguredValues(NativeMapRequest r, int layer)
    {
        var values = new int[PixelCount(r)];
        var noise = r.NoiseParameters ?? Array.Empty<NoiseParameter>();
        var amplitudes = new double[16 * noise.Count];
        var salts = new ulong[2 * noise.Count];
        for (int i = 0; i < noise.Count; i++)
        {
            var parameter = noise[i];
            parameter.Amplitudes.CopyTo(amplitudes, 16 * i);
            salts[2 * i] = parameter.SaltLo;
            salts[2 * i + 1] = parameter.SaltHi;
        }
        var rules = r.BiomeOverrides ?? Array.Empty<BiomeOverride>();
        var table = layer == 0 ? r.BiomeTable : null;
        Check(cv_configured_values(r.Engine, r.Seed, r.LargeFlag, layer, r.Scale, Cell(r.X, r.Scale), Cell(r.Z, r.Scale),
            r.Y, r.Width, r.Height, noise.Select(p => p.Channel).ToArray(), noise.Select(p => p.FirstOctave).ToArray(),
            noise.Select(p => p.Amplitudes.Length).ToArray(), amplitudes, salts, noise.Count,
            rules.SelectMany(rule => rule.Bounds).ToArray(), rules.Count, values, values.Length,
            table?.Order ?? 0, table?.Steps ?? Array.Empty<int>(), table?.Steps.Length ?? 0,
            table?.Parameters ?? Array.Empty<int>(), table?.Parameters.Length / 2 ?? 0,
            table?.Nodes ?? Array.Empty<ulong>(), table?.Nodes.Length ?? 0));
        return values;
    }

    internal static int BiomeAt(NativeMapRequest r, int x, int z)
    {
        if (r.HasRules || r.HasNoise || r.HasTable)
            return Biomes(r with { X = x, Z = z, Width = 1, Height = 1, Scale = 1 })[0];
        int id = cv_biome_at(r.Engine, r.Seed, r.Dimension, r.LargeFlag, x, r.Y, z);
        Check(id);
        return id;
    }

    internal static string BiomeName(NativeMapRequest r, int id)
    {
        if (id >= 256) return r.BiomeOverrides![id - 256].Name;
        if (r.HasTable && r.BiomeTable!.Biomes.TryGetValue(id, out var info)) return info.Name;
        return Marshal.PtrToStringUTF8(cv_biome_name(r.Engine, id)) ?? $"Biome {id}";
    }

    internal static bool HasBiome(NativeMapRequest r, int id) => id >= 256
        ? r.HasRules && id - 256 < r.BiomeOverrides!.Count
        : r.HasTable ? r.BiomeTable!.Nodes.Any(node => node >> 48 == (ulong)(0xff00 | id))
        : cv_biome_available(r.Engine, r.Dimension, id) != 0;

    internal static string Sample(NativeMapRequest r, int x, int z)
    {
        string name = BiomeName(r, BiomeAt(r, x, z));
        if (r.Layer == 0) return name;
        int value;
        if (r.HasNoise)
            value = ConfiguredValues(r with { X = x, Z = z, Scale = 1, Width = 1, Height = 1 }, r.Layer)[0];
        else
            Check(cv_climate_at(r.Engine, r.Seed, r.LargeFlag, r.Layer, x, r.Y, z, out value));
        return $"{name}  ·  {(value / 10000.0).ToString("0.0000", CultureInfo.InvariantCulture)}";
    }

    internal static IReadOnlyList<StructureType> StructureTypes(string generator, int dimension)
    {
        int version = EngineId(generator);
        var items = new List<StructureType>();
        for (int i = 0; i < cv_structure_type_count(); i++)
        {
            var name = Marshal.PtrToStringUTF8(cv_structure_name(version, dimension, i));
            if (name != null) items.Add(new(i, name));
        }
        return items;
    }

    internal static IReadOnlyList<MapStructure> FindStructures(NativeMapRequest r, int type)
    {
        if (!r.StructuresEnabled) throw new InvalidOperationException("此版本配置未启用结构定位。");
        var name = Marshal.PtrToStringUTF8(cv_structure_name(r.Engine, r.Dimension, type))
            ?? throw new ArgumentException("此维度没有该结构。");
        int right = checked(r.X + r.Width * r.Scale - 1);
        int bottom = checked(r.Z + r.Height * r.Scale - 1);
        var positions = new Position[4096];
        int count = cv_structures(r.Engine, r.Seed, r.Dimension, r.LargeFlag, type,
            r.X, r.Z, right, bottom, positions, positions.Length);
        Check(count);
        if (count > positions.Length) throw new InvalidOperationException("视野内的结构超过 4096 个，请放大地图后重试。");
        return positions.Take(count).Select(p => new MapStructure(name, p.X, p.Z)).ToArray();
    }

    private static void Check(int code)
    {
        if (code == -4) throw new InvalidOperationException("查询区域过大，请放大地图后重试。");
        if (code < 0) throw new InvalidOperationException($"生成器未能完成查询（{code}）。请检查所选图层、维度和坐标。");
    }
}
