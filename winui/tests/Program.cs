using System.Reflection;
using System.Runtime.InteropServices;
using CubiomesViewer.WinUI;
using Cubiomes.Profile;

if (args.Length != 1) throw new ArgumentException("Pass the directory of a published Windows x64 viewer.");
var root = Path.GetFullPath(args[0]);
var dll = Path.Combine(root, "CubiomesProfile.dll");
foreach (var assembly in new[] { Assembly.GetExecutingAssembly(), typeof(ProfileGenerator).Assembly })
    NativeLibrary.SetDllImportResolver(assembly, (name, _, _) =>
        name == "CubiomesProfile" ? NativeLibrary.Load(dll) : IntPtr.Zero);
var catalog = ProfileCatalog.Load(NativeMap.Versions, Path.Combine(root, "Profiles", "examples"));
Check(catalog.Diagnostics.Count == 0, string.Join(Environment.NewLine, catalog.Diagnostics));

NativeMapRequest Map(string id)
{
    var p = catalog.Profiles.Single(v => v.Id == id);
    return new(p.GeneratorVersion, -3829811542736183482, 0, 0, 68148, 80990, 77, 1,
        76, 83, p.LargeBiomes, p.BiomeOverrides, p.EnableStructures, p.NoiseParameters, p.BiomeTable);
}

static void Check(bool ok, string what)
{
    if (!ok) throw new InvalidDataException(what);
}

var original = Map("26.2");
var alias = Map("compatible-release-example");
Check(NativeMap.Render(alias).SequenceEqual(NativeMap.Render(original)), "Alias differs from its base.");
var noise = Map("temperature-octaves-example") with { Layer = 1, Scale = 4 };
var oldNoise = NativeMap.Render(original with { Layer = 1, Scale = 4 });
var newNoise = NativeMap.Render(noise);
Check(!oldNoise.SequenceEqual(newNoise), "Configured temperature field did not change.");
var builtInOctave = noise.NoiseParameters![0] with { FirstOctave = -10 };
Check(oldNoise.SequenceEqual(NativeMap.Render(noise with { NoiseParameters = new[] { builtInOctave } })),
    "Vanilla parameters in JSON did not reproduce the native temperature field.");

var fromTable = catalog.Profiles.Single(p => p.BiomeTable != null);
var adapted = Map(fromTable.Id);
Check(adapted.Generator == "26.2", "The table example must start with the older noise generator.");
var newer = Map("26.3");
foreach (int scale in new[] { 1, 4, 16, 64, 256 })
{
    var a = adapted with { Scale = scale };
    var b = newer with { Scale = scale };
    Check(NativeMap.Biomes(a).SequenceEqual(NativeMap.Biomes(b)), $"Imported biome IDs differ at scale {scale}.");
    Check(NativeMap.Render(a).SequenceEqual(NativeMap.Render(b)), $"Imported biome palette differs at scale {scale}.");
}
Check(NativeMap.BiomeAt(adapted, 68148, 80990) == 188, "Failed to locate the 26.3 dappled forest.");
Check(NativeMap.Sample(adapted, 68148, 80990).EndsWith("dappled_forest", StringComparison.Ordinal),
    "Point inspection did not resolve external biome metadata.");
var rules = Map("climate-rules-example");
var all = rules.BiomeOverrides![0] with { Bounds = Enumerable.Repeat(new[] { int.MinValue, int.MaxValue }, 6).SelectMany(v => v).ToArray() };
var covered = adapted with { BiomeOverrides = new[] { all }, NoiseParameters = noise.NoiseParameters };
Check(NativeMap.Biomes(covered).All(id => id == 256), "Combined profile did not honor the climate override.");
var pixels = NativeMap.Render(covered);
Check(pixels[0] == (byte)all.Rgb && pixels[1] == (byte)(all.Rgb >> 8) &&
    pixels[2] == (byte)(all.Rgb >> 16) && pixels[3] == 255, "Unexpected rule color in BGRA.");
Console.WriteLine($"PASS: {NativeMap.Versions.Count} engines; JSON aliases, noise, biome rules, external 26.3 table, colors and point inspection.");
