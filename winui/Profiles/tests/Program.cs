using System.Text.Json.Nodes;
using CubiomesViewer.WinUI.Profiles;

string[] engines = ["Beta 1.7", "Beta 1.8", "1.0", "1.17", "1.18", "26.2", "26.3"];
string examples = Path.Combine(AppContext.BaseDirectory, "examples");
var catalog = ProfileCatalog.Load(engines, examples);
Check(catalog.Diagnostics.Count == 0, string.Join(Environment.NewLine, catalog.Diagnostics));
Check(catalog.Profiles.Count == engines.Length + 4, "Discover four profiles, excluding nested table files.");
Check(catalog.Profiles[^1].Dimensions.SequenceEqual([0, -1]), "Beta dimensions");
Check(catalog.Profiles[4].Id == "26.3", "Built-in version ordering");
var alias = catalog.Profiles.Single(p => p.Id == "compatible-release-example");
Check(alias.IsCustom && alias.DefaultY == 64 && alias.DefaultScale == 4 && !alias.EnableStructures, "Alias defaults");
var biome = catalog.Profiles.Single(p => p.Id == "climate-rules-example").BiomeOverrides.Single();
Check(biome.Name == "example:cool_wetlands" && biome.Rgb == 0x157c86 &&
    biome.Bounds.SequenceEqual([-10000, -2500, 3500, 10000, int.MinValue, int.MaxValue,
        int.MinValue, int.MaxValue, int.MinValue, int.MaxValue, int.MinValue, int.MaxValue]), "Climate rule packing");
var noise = catalog.Profiles.Single(p => p.Id == "temperature-octaves-example").NoiseParameters.Single();
Check(noise.Channel == 0 && noise.FirstOctave == -11 && noise.Amplitudes.SequenceEqual([1.5, 0, 1, 0, 0, 0]), "Noise parameters");
Check(noise.SaltLo == 0x5c7e6b29735f0d7f && noise.SaltHi == 0xf7d86f1bbc734988, "cubiomes temperature salt");
var table = catalog.Profiles.Single(p => p.Id == "26.3-biome-table").BiomeTable!;
Check(table.Nodes.Length == 9113 && table.Parameters.Length == 286 && table.Order == 6 &&
    table.Steps.SequenceEqual([1555, 259, 43, 7, 1, 0]) && table.Nodes[0] == 0x0001656565656565, "26.3 table dimensions");
Check(table.Biomes[188] == new TableBiome("minecraft:dappled_forest", 0xeb9234), "Dappled forest metadata");

var scratch = Directory.CreateTempSubdirectory("cubiomes-profiles-");
try
{
    string path = Path.Combine(scratch.FullName, "edited.json");
    string source = File.ReadAllText(Path.Combine(examples, "noise-parameters.json"));
    string[] names = ["temperature", "humidity", "continentalness", "erosion", "shift", "weirdness"];
    var all = JsonNode.Parse(source)!;
    var array = all["noiseParameters"]!.AsArray();
    var prototype = array[0]!.DeepClone();
    array.Clear();
    for (int i = 0; i < names.Length; i++)
    {
        var entry = prototype.DeepClone();
        entry["channel"] = names[i];
        array.Add(entry);
    }
    File.WriteAllText(path, all.ToJsonString());
    Check(ProfileCatalog.LoadFile(engines, path).Profiles[0].NoiseParameters
        .Select(n => n.Channel).SequenceEqual(Enumerable.Range(0, 6)), "Six native channel IDs");

    foreach ((string field, string json) in new (string, string)[]
    {
        ("channel", "\"depth\""), ("noiseId", "\"bad resource name\""), ("firstOctave", "-17"),
        ("firstOctave", "1"), ("amplitudes", "[]"), ("amplitudes", "[0]"), ("amplitudes", "[1,-1]"),
        ("amplitudes", "[17]"), ("amplitudes", "[0,0,0,0,0,0,0,0,0,0,0,0,1]"),
        ("amplitudes", "[1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]")
    })
        Reject(doc => doc["noiseParameters"]![0]![field] = JsonNode.Parse(json), field);
    Reject(doc => doc["enableStructures"] = true, "Structure conflict");
    Reject(doc => doc["dimensions"] = new JsonArray("nether"), "Dimension conflict");
    Reject(doc => doc["generatorVersion"] = "1.17", "Legacy generator");
    Reject(doc => doc["noiseParameters"]!.AsArray().Add(prototype.DeepClone()), "Duplicate channel");
    Reject(doc => doc["schemaVersion"] = 9, "Unknown schema");

    string tables = Directory.CreateDirectory(Path.Combine(scratch.FullName, "tables")).FullName;
    string data = Path.Combine(tables, "custom.json");
    var withTable = JsonNode.Parse(source)!;
    withTable["biomeTable"] = "tables/custom.json";
    File.WriteAllText(path, withTable.ToJsonString());
    const string tiny = """
        {"order":2,"steps":[1,0],"parameters":[[0,0]],
         "nodes":["0001000000000000","FF01000000000000","FF02000000000000"]}
        """;
    File.WriteAllText(data, tiny);
    Check(ProfileCatalog.LoadFile(engines, path).Profiles[0].BiomeTable!.Nodes.Length == 3, "Noise + external tree");
    foreach (string invalid in new[] {
        tiny.Replace("[1,0]", "[2,0]"), tiny.Replace("000100", "000200"),
        tiny.Replace("FF0100", "000100"), tiny.Replace("FF0100", "FF0101"),
        tiny.Replace("FF0200", "INVALID"), tiny.Replace("[0,0]", "[1,0]") })
    {
        File.WriteAllText(data, invalid);
        Check(ProfileCatalog.LoadFile(engines, path).Diagnostics.Count == 1, invalid);
    }
    foreach (string badReference in new[] { "tables/missing.json", "../surprise.json", "" })
        Reject(doc => doc["biomeTable"] = badReference, "Invalid external table reference");

    File.Copy(Path.Combine(examples, "compatible-version.json"), Path.Combine(scratch.FullName, "good.json"));
    File.WriteAllText(path, "{");
    var reloaded = ProfileCatalog.Load(engines, scratch.FullName);
    Check(reloaded.Diagnostics.Count == 1 && reloaded.Profiles[0].Id == alias.Id, "Invalid file isolation");
    File.WriteAllText(path, File.ReadAllText(Path.Combine(scratch.FullName, "good.json")));
    Check(ProfileCatalog.Load(engines, scratch.FullName).Diagnostics.Count == 1, "Duplicate ID on reload");

    void Reject(Action<JsonNode> change, string label)
    {
        var doc = JsonNode.Parse(source)!;
        change(doc);
        File.WriteAllText(path, doc.ToJsonString());
        var result = ProfileCatalog.LoadFile(engines, path);
        Check(result.Diagnostics.Count == 1 && result.Profiles.Count == engines.Length, label);
    }
}
finally
{
    scratch.Delete(recursive: true);
}
Console.WriteLine("Profile examples, climate bounds, noise registry, octave limits, 26.3 table, invalid tree and reload checks passed.");

static void Check(bool condition, string label)
{
    if (!condition) throw new InvalidOperationException(label);
}
