// CPU-only differential checks. Link to cubiomes, without CUDA or Qt.
#include "cubiomes/finders.h"
#include "src/cuda_structures.cuh"
#include "src/cuda_voronoi.cuh"

#include <cstdio>
#include <cstdlib>
#include <vector>

static unsigned placements, listFilters, sourceCells;

static void require(bool result, const char *label, int mc, int type, uint64_t seed, int x, int z)
{
    if (!result) {
        std::fprintf(stderr, "%s: MC %d, type %d, seed %llu, x %d, z %d\n",
                     label, mc, type, (unsigned long long)seed, x, z);
        std::exit(1);
    }
}

// Install the same kind of provider used by the viewer for user salt overrides.
static int customSalt(int type, int mc, StructureConfig *sc)
{
    if (!getStructureConfig_default(type, mc, sc))
        return 0;
    sc->salt = -1555373789 + type;
    return 1;
}

static cuda_structures::Config config(StructureConfig sc)
{
    using namespace cuda_structures;
    int kind = Uniform;
    if (sc.structType == Monument || sc.structType == Mansion) kind = Triangular;
    if (sc.structType == Treasure) kind = BuriedTreasure;
    return {sc.salt, sc.regionSize, sc.chunkRange, kind};
}

static void checkPlacement(StructureConfig sc, int mc, uint64_t seed, int rx, int rz)
{
    using namespace cuda_structures;
    Pos p = {};
    bool found = getStructurePos(sc.structType, mc, seed, rx, rz, &p) != 0;
    unsigned short packed = offset(config(sc), seed, rx, rz);
    bool treasure = sc.structType == Treasure;
    require(found == (packed != 0xffff), "candidate existence", mc, sc.structType, seed, rx, rz);
    if (found)
        require(blockCoord(rx, sc.regionSize, packed & 255, treasure) == p.x &&
                blockCoord(rz, sc.regionSize, packed >> 8, treasure) == p.z,
                "candidate position", mc, sc.structType, seed, rx, rz);
    ++placements;
}

static void checkList(StructureConfig sc, int mc, uint64_t seed, int x1, int z1, int x2, int z2)
{
    int span = sc.regionSize * 16;
    cuda_structures::ListBatch batch = {config(sc), x1, z1, x2, z2,
        (int)floordiv(x1, span), (int)floordiv(z1, span),
        (int)floordiv(x2, span), (int)floordiv(z2, span), 0, 1};
    int expected = 0;
    // Start one region outside each edge to test clipping and signed division.
    for (int rx = batch.rx1-1; rx <= batch.rx2+1; ++rx) {
        for (int rz = batch.rz1-1; rz <= batch.rz2+1; ++rz) {
            Pos p;
            if (getStructurePos(sc.structType, mc, seed, rx, rz, &p) &&
                p.x >= x1 && p.x <= x2 && p.z >= z1 && p.z <= z2)
                ++expected;
        }
    }
    for (int threshold : {1, 2, 4, expected+1}) {
        batch.minCount = threshold;
        require(cuda_structures::matches(batch, seed) == (expected >= threshold),
                "seed list filter", mc, sc.structType, seed, x1, z1);
        ++listFilters;
    }
}

static void checkStructures()
{
    const int types[] = {Feature, Desert_Pyramid, Jungle_Pyramid, Swamp_Hut, Igloo, Village,
        Ocean_Ruin, Shipwreck, Ruined_Portal, Ruined_Portal_N, Ancient_City, Trail_Ruins,
        Trial_Chambers, Abandoned_Camp, Monument, Mansion, Treasure, Fortress};
    const int versions[] = {MC_1_8, MC_1_12, MC_1_13, MC_1_15, MC_1_16_1, MC_1_17, MC_1_18, MC_NEWEST};
    uint64_t seeds[40] = {0, UINT64_MAX, 1, 1ULL<<48, (7ULL<<48)+1};
    for (unsigned i = 5; i < 40; ++i)
        seeds[i] = seeds[i-1] * 6364136223846793005ULL + 1442695040888963407ULL;
    for (int mc : versions) {
        for (int type : types) {
            StructureConfig sc;
            if ((type == Fortress && mc < MC_1_18) || !getStructureConfig(type, mc, &sc))
                continue;
            for (uint64_t seed : seeds) {
                for (int rx : {-20543, -3, -1, 0, 1, 12798})
                    for (int rz : {-30719, -7, 0, 2, 17})
                        checkPlacement(sc, mc, seed, rx, rz);
                int span = sc.regionSize*16;
                checkList(sc, mc, seed, -span-10, -span, span/2+9, span+13);
                Pos p;
                if (getStructurePos(type, mc, seed, -1, -2, &p)) {
                    checkList(sc, mc, seed, p.x, p.z, p.x, p.z);
                    checkList(sc, mc, seed, p.x+1, p.z, p.x+1, p.z);
                }
            }
        }
    }

    // Invert the Java LCG to force floats on either side of 0.01 exactly.
    StructureConfig sc;
    getStructureConfig(Treasure, MC_NEWEST, &sc);
    for (uint64_t v : {167771ULL, 167772ULL, 167773ULL, 167774ULL}) {
        int rx = -123, rz = 57;
        uint64_t state = (((v<<24)-11) * 0xdfe05bcb1365ULL) & 0xffffffffffffULL;
        uint64_t seed = (state ^ 0x5deece66dULL) - rx*341873128712ULL - rz*132897987541ULL - sc.salt;
        Pos p;
        require((getStructurePos(Treasure, MC_NEWEST, seed, rx, rz, &p) != 0) == (v <= 167772),
                "treasure threshold fixture", MC_NEWEST, Treasure, seed, rx, rz);
        checkPlacement(sc, MC_NEWEST, seed, rx, rz);
    }
}

static void checkVoronoi()
{
    const Range ranges[] = {
        {1, -36, -13, 79, 65, -63, 1}, {1, 308, -57, 68, 71, 0, 1},
        {1, -29998301, 29997198, 91, 52, 319, 1}, {1, -1, -2, 513, 9, 61, 1},
    };
    for (uint64_t seed : {0ULL, 1ULL, 1ULL<<48, ~0ULL}) {
        Generator g;
        setupGenerator(&g, MC_NEWEST, seed == 1 ? LARGE_BIOMES : 0);
        applySeed(&g, DIM_OVERWORLD, seed);
        for (Range r : ranges) {
            Range s = getVoronoiSrcRange(r);
            cuda_voronoi::Tile t{g.sha, r.x, r.y, r.z, r.sx, r.sx*r.sz,
                                 s.x, s.y, s.z, s.sx, s.sz};
            std::vector<int> result(getMinCacheSize(&g, r.scale, r.sx, r.sy, r.sz));
            std::vector<int> src(getMinCacheSize(&g, s.scale, s.sx, s.sy, s.sz));
            require(genBiomes(&g, result.data(), r) == 0 && genBiomes(&g, src.data(), s) == 0,
                    "Voronoi reference map", g.mc, -1, seed, r.x, r.z);
            for (int i = 0; i < t.count; ++i) {
                int cx, cy, cz;
                int x = r.x + i%r.sx, z = r.z + i/r.sx;
                voronoiAccess3D(g.sha, x, r.y, z, &cx, &cy, &cz);
                int expected = ((cy-s.y)*s.sz + cz-s.z)*s.sx + cx-s.x;
                int actual = cuda_voronoi::sourceIndex(t, i);
                require(actual == expected && actual >= 0 && (size_t)actual < src.size()
                        && src[actual] == result[i], "Voronoi source and biome", g.mc, -1, seed, x, z);
                ++sourceCells;
            }
        }
    }
}

int main()
{
    checkStructures();
    setStructureConfigProvider(customSalt);
    checkStructures();
    setStructureConfigProvider(nullptr);
    checkVoronoi();
    std::printf("%u candidate placements, %u seed filters, %u Voronoi source cells matched cubiomes (CPU).\n",
                placements, listFilters, sourceCells);
}
