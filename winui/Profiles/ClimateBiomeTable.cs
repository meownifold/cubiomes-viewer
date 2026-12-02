using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace CubiomesViewer.WinUI.Profiles;

public sealed record TableBiome(string Name, int Rgb);

public sealed record ClimateBiomeTable(
    int Order, int[] Steps, int[] Parameters, ulong[] Nodes, IReadOnlyDictionary<int, TableBiome> Biomes)
{
    internal static ClimateBiomeTable Load(string profilePath, string reference)
    {
        string[] parts = reference.Split('/', '\\');
        if (Path.IsPathRooted(reference) || !reference.EndsWith(".json", StringComparison.OrdinalIgnoreCase) ||
            parts.Any(p => p is "" or "." or ".." || p.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0))
            throw new InvalidDataException("biomeTable 必须是相对配置目录的 JSON 路径，例如 tables/btree263.json。");
        string directory = Path.GetDirectoryName(Path.GetFullPath(profilePath))!;
        try
        {
            using var stream = File.OpenRead(Path.Combine(directory, Path.Combine(parts)));
            var file = JsonSerializer.Deserialize(stream, ProfileJsonContext.Default.BiomeTableFile)
                ?? throw new InvalidDataException("JSON 对象为空。");
            return Decode(file);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidDataException)
        {
            throw new InvalidDataException($"{reference}：{e.Message}", e);
        }
    }

    private static ClimateBiomeTable Decode(BiomeTableFile file)
    {
        if (file.Order is < 2 or > 16 || file.Steps is not { Length: >= 1 and <= 16 } steps || steps[^1] != 0)
            throw new InvalidDataException("order 须为 2 到 16，steps 须有 1 到 16 项并以 0 结尾。");
        for (int i = steps.Length - 2; i >= 0; i--)
            if (steps[i] != (long)steps[i+1] * file.Order + 1)
                throw new InvalidDataException($"steps[{i}] 与分支数量及下层步长不一致。");

        if (file.Parameters is not { Length: >= 1 and <= 256 } pairs)
            throw new InvalidDataException("parameters 需有 1 到 256 个整数区间。");
        var parameters = new int[2 * pairs.Length];
        for (int i = 0; i < pairs.Length; i++)
        {
            if (pairs[i] is not { Length: 2 } pair || pair[0] < -1000000 || pair[1] > 1000000 || pair[0] > pair[1])
                throw new InvalidDataException($"parameters[{i}] 须为 −1000000 到 1000000 内的整数闭区间。");
            parameters[2*i] = pair[0];
            parameters[2*i+1] = pair[1];
        }
        if (file.Nodes is not { Length: >= 1 and <= 0xff00 } words)
            throw new InvalidDataException("nodes 须有 1 到 65280 项。");
        var nodes = new ulong[words.Length];
        for (int i = 0; i < nodes.Length; i++)
        {
            if (words[i] is not { Length: 16 } value ||
                !ulong.TryParse(value, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out nodes[i]))
                throw new InvalidDataException($"nodes[{i}] 须为 16 位十六进制字符串。");
            for (int axis = 0; axis < 6; axis++)
                if (RangeIndex(nodes[i], axis) >= pairs.Length)
                    throw new InvalidDataException($"nodes[{i}] 引用了不存在的气候区间。");
        }

        var biomes = new Dictionary<int, TableBiome>();
        foreach (var biome in file.Biomes ?? [])
        {
            if (biome is null || biome.Id is < 0 or > 255 || biome.Name is null ||
                !ProfileCatalog.ResourceName.IsMatch(biome.Name) || biome.Color is not { Length: 7 } color ||
                color[0] != '#' || !int.TryParse(color.AsSpan(1), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out int rgb))
                throw new InvalidDataException("biomes 的每项需包含 0 到 255 的 id、带命名空间的 name 和 #RRGGBB 格式的 color。");
            if (!biomes.TryAdd(biome.Id, new TableBiome(biome.Name, rgb)))
                throw new InvalidDataException($"biomes 中的 id {biome.Id} 重复。");
        }

        var table = new ClimateBiomeTable(file.Order, steps, parameters, nodes, biomes);
        table.ValidateTopology();
        return table;
    }

    private static int RangeIndex(ulong node, int axis) => (int)((node >> (8 * axis)) & 0xff);

    private void ValidateTopology()
    {
        var visited = new bool[Nodes.Length];
        Visit(0, 0, -1);
        if (visited.Contains(false))
            throw new InvalidDataException("树包含从根节点不可达的节点。");

        void Visit(int index, int depth, int parent)
        {
            if (visited[index])
                throw new InvalidDataException($"nodes[{index}] 被重复引用。");
            visited[index] = true;
            ulong node = Nodes[index];
            // The root is a sentinel. Every other internal node provides a bounding box for pruning.
            if (parent > 0)
            {
                for (int axis = 0; axis < 6; axis++)
                {
                    int childPair = 2 * RangeIndex(node, axis);
                    int parentPair = 2 * RangeIndex(Nodes[parent], axis);
                    if (Parameters[childPair] < Parameters[parentPair] || Parameters[childPair+1] > Parameters[parentPair+1])
                        throw new InvalidDataException($"nodes[{index}] 的气候范围超出了父节点。");
                }
            }
            bool leaf = (node >> 56) == 0xff;
            if (Steps[depth] == 0)
            {
                if (!leaf)
                    throw new InvalidDataException($"nodes[{index}] 位于叶级，但未编码生物群系。");
                return;
            }
            // cubiomes omits unneeded levels at the end of a partial tree.
            while (Steps[depth] != 0 && (long)index + Steps[depth] >= Nodes.Length)
                depth++;
            int step = Steps[depth];
            if (leaf || step == 0 || (int)(node >> 48) != index + 1)
                throw new InvalidDataException($"nodes[{index}] 的子节点指针或层级无效。");
            for (int child = index + 1, n = 0; n < Order && child < Nodes.Length; n++, child += step)
                Visit(child, depth + 1, index);
        }
    }
}

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed class BiomeTableFile
{
    public required int Order { get; init; }
    public required int[] Steps { get; init; }
    public required int[][] Parameters { get; init; }
    public required string[] Nodes { get; init; }
    public TableBiomeFile[]? Biomes { get; set; }
}

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed class TableBiomeFile
{
    public required int Id { get; init; }
    public required string Name { get; init; }
    public required string Color { get; init; }
}
