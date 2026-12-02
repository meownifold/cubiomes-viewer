// CPU-only differential test for the End kernel and its production tile adapter.
// Link with cuda_biomes.cpp and the normal cubiomes objects, without a driver.
#include "src/cuda_biomes.h"
#include "src/cuda_biomes.cuh"
#include "src/viewercuda.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static bool allowLaunch = true;
bool viewerCudaEnabled() { return true; }

bool viewerCudaRun(const char *entry, unsigned threads, void *params,
        const void *input, size_t inputBytes, void *output, size_t outputBytes)
{
    using namespace viewer_end;
    if (!allowLaunch)
        return false;
    Tile t = *static_cast<Tile *>(params);
    int columns = (t.width + tileWidth-1) / tileWidth;
    int rows = (t.height + tileHeight-1) / tileHeight;
    if (strcmp(entry, "viewerEndBiomes") || inputBytes != 256 ||
            outputBytes != (size_t)t.width*t.height || threads != (unsigned)(columns*rows*blockSize))
        std::abort();
    auto *perm = static_cast<const unsigned char *>(input);
    auto *out = static_cast<unsigned char *>(output);
    for (int bz = 0; bz < t.height; bz += tileHeight) {
        for (int bx = 0; bx < t.width; bx += tileWidth) {
            std::vector<Island> islands;
            for (int i = 0; i < haloWidth * haloHeight; ++i) {
                int ax = t.x + bx + i%haloWidth - 6;
                int az = t.z + bz + i/haloWidth - 6;
                int weight = islandWeight(perm, ax, az);
                if (weight)
                    islands.push_back({ax, az, weight});
            }
            for (int lane = 0; lane < blockSize; ++lane) {
                int x = bx + lane%tileWidth, z = bz + lane/tileWidth;
                if (x < t.width && z < t.height)
                    out[z*t.width+x] = biome(t.x+x, t.z+z, t.outerRings, islands.data(), (int)islands.size());
            }
        }
    }
    return true;
}

int main()
{
    const Range cases[] = {
        {16, -91, -24, 171, 31, 0, 1},  // central island and both signs
        {16, -141, 293, 81, 53, 0, 1},
        {4, -697, -1307, 167, 139, 11, 1}, // non-aligned quarter-scale clipping
        {4, 388, -341, 224, 199, -17, 1},
        {16, -23191, 2, 79, 29, 0, 1},  // crosses the first outer ring
        {16, 900003, -11275, 57, 39, 0, 1}, // rounded float island weights
    };
    const uint64_t seeds[] = {0, 1, 0xb6e04323981630ULL, UINT64_MAX};
    unsigned long long checked = 0;
    for (int mc : {MC_1_9, MC_1_13, MC_1_14, MC_NEWEST}) {
        for (uint64_t seed : seeds) {
            Generator g = {};
            g.dim = DIM_END;
            g.mc = mc;
            setEndSeed(&g.en, mc, seed);
            for (Range r : cases) {
                std::vector<int> expect(r.sx*r.sz), actual(expect.size(), -1);
                if (genEndScaled(&g.en, expect.data(), r, mc, 0) ||
                        !cudaEndBiomeTile(g, r, actual.data()))
                    return 1;
                for (size_t i = 0; i < actual.size(); ++i) {
                    if (expect[i] != actual[i]) {
                        std::fprintf(stderr, "MC %d seed %llu x %d z %d expected %d got %d\n",
                                mc, (unsigned long long)seed, r.x+(int)i%r.sx, r.z+(int)i/r.sx,
                                expect[i], actual[i]);
                        return 1;
                    }
                }
                checked += expect.size();
            }
            allowLaunch = false;
            std::vector<int> untouched(cases[0].sx*cases[0].sz, -1);
            if (cudaEndBiomeTile(g, cases[0], untouched.data()))
                return 1;
            for (int id : untouched)
                if (id != -1)
                    return 1;
            allowLaunch = true;
        }
    }
    std::printf("%llu End biome IDs matched cubiomes (CPU).\n", checked);
}
