#include "cuda_biomes.h"
#include "cuda_biomes.cuh"
#include "viewercuda.h"

#include <algorithm>
#include <vector>

bool cudaEndBiomeTile(const Generator &g, Range r, int *ids)
{
    using namespace viewer_end;
    static_assert(the_end == int(central) && small_end_islands == int(smallIslands) &&
                  end_midlands == int(midlands) && end_highlands == int(highlands) &&
                  end_barrens == int(barrens), "End biome IDs must match cubiomes");
    if (g.dim != DIM_END || g.mc < MC_1_9 || (r.scale != 4 && r.scale != 16) ||
            r.sy != 1 || r.sx < 1 || r.sz < 1 || !ids || !viewerCudaEnabled())
        return false;

    // Keep CPU fallback for extreme coordinates where cubiomes' float island
    // weight can exceed the range of its conversion to unsigned int.
    int shift = r.scale == 4 ? 2 : 0;
    long long lastX = ((long long)r.x + r.sx-1) >> shift;
    long long lastZ = ((long long)r.z + r.sz-1) >> shift;
    Tile tile = {r.x >> shift, r.z >> shift, 0, 0, g.mc > MC_1_13};
    if (tile.x < -1000000 || tile.z < -1000000 || lastX > 1000000 || lastZ > 1000000)
        return false;
    tile.width = int(lastX-tile.x+1);
    tile.height = int(lastZ-tile.z+1);
    long long cells = (long long)tile.width * tile.height;
    if (cells < 1024 || cells > 1024 * 1024)
        return false;

    int columns = (tile.width + tileWidth-1) / tileWidth;
    int rows = (tile.height + tileHeight-1) / tileHeight;
    std::vector<unsigned char> chunks((size_t)cells);
    if (!viewerCudaRun("viewerEndBiomes", columns * rows * blockSize, &tile,
                       g.en.perlin.d, 256, chunks.data(), chunks.size()))
        return false;

    if (r.scale == 16) {
        std::copy(chunks.begin(), chunks.end(), ids);
    } else {
        for (int z = 0; z < r.sz; ++z) {
            int row = (((r.z+z) >> 2) - tile.z) * tile.width;
            for (int x = 0; x < r.sx; ++x)
                ids[(size_t)z*r.sx+x] = chunks[row + ((r.x+x) >> 2) - tile.x];
        }
    }
    return true;
}
