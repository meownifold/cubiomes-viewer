#include "spawnbiomes.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <vector>

bool isSpawnBiomeTarget(int mc, int id)
{
    return isOverworld(mc,id) && id != lush_caves && id != dripstone_caves &&
        id != deep_dark && id != sulfur_caves;
}

// QWorld::estimateSurface uses floor(mapApproxHeight(x >> 2, z >> 2)).
bool genEstimatedSurface(const Generator &g, Range r, int *ids, int *heights)
{
    int qx = r.x >> 2, qz = r.z >> 2;
    int qw = ((r.x+r.sx-1) >> 2)-qx+1, qh = ((r.z+r.sz-1) >> 2)-qz+1;
    std::vector<float> estimates(qw*qh);
    if (mapApproxHeight(estimates.data(),nullptr,&g,nullptr,qx,qz,qw,qh))
        return false;
    auto bounds = std::minmax_element(estimates.begin(), estimates.end());
    int low = (int(std::floor(*bounds.first))-2) >> 2;
    int high = ((int(std::floor(*bounds.second))-2) >> 2)+1;
    const Range src = getVoronoiSrcRange(r);
    std::vector<int> cache(size_t(high-low+1)*src.sz*src.sx,-1);
    for (int j=0; j<r.sz; ++j) {
        int z = r.z+j;
        for (int i=0; i<r.sx; ++i) {
            int x = r.x+i;
            int y = int(std::floor(estimates[((z>>2)-qz)*qw+((x>>2)-qx)]));
            if (heights) heights[j*r.sx+i] = y;
            int x4,y4,z4;
            voronoiAccess3D(g.sha,x,y,z,&x4,&y4,&z4);
            int &id = cache[((y4-low)*src.sz+(z4-src.z))*src.sx+(x4-src.x)];
            if (id < 0)
                id = sampleBiomeNoise(&g.bn,nullptr,x4,y4,z4,nullptr,0);
            ids[j*r.sx+i] = id;
        }
    }
    return true;
}

static bool collectCpuMinima(const Generator &g,Range area,bool surface,SpawnBiomeResult &result,
                             std::vector<int> &cache)
{
    // Surface sampling keeps a range of Y levels per column. Bound the CPU
    // working set even when a larger GPU tile falls back midway through a list.
    constexpr int tile = 512;
    for (int dz=0; dz<area.sz; dz+=tile) {
        for (int dx=0; dx<area.sx; dx+=tile) {
            Range r{1,area.x+dx,area.z+dz,std::min(tile,area.sx-dx),
                    std::min(tile,area.sz-dz),area.y,1};
            cache.resize(getMinCacheSize(&g,1,r.sx,1,r.sz));
            if (surface ? !genEstimatedSurface(g,r,cache.data()) : genBiomes(&g,cache.data(),r)!=0)
                return false;
            for (int j=0; j<r.sz; ++j) {
                int z = r.z-result.spawn.z+j;
                for (int i=0; i<r.sx; ++i) {
                    int x = r.x-result.spawn.x+i;
                    int length = std::max(-2*std::min(x,z),2*std::max(x,z)+1);
                    int &minimum = result.minSide[cache[j*r.sx+i]];
                    minimum = std::min(minimum,length);
                }
            }
        }
    }
    return true;
}

bool scanSpawnBiomes(uint64_t seed, int mc, int side, bool surface, bool useCuda,
        ClimatePrecision precision, SpawnBiomeResult &result, bool matchesOnly)
{
    if (mc < MC_1_18 || side < 1 || side == INT_MAX) return false;
    Generator g;
    setupGenerator(&g,mc,0);
    applySeed(&g,DIM_OVERWORLD,seed);
    result.spawn = getSpawn(&g);
    result.minSide.fill(INT_MAX);
    result.usedCpu = result.usedCuda = result.ruledOut = false;

    // Four GPU submissions cover the default 3072 square. The map and CPU
    // paths retain their own tile sizes.
    constexpr int tile = 1536;
    std::vector<int> cache;
    const int low = -(side/2), end = low+side;
    if (useCuda && matchesOnly) {
        unsigned required[4]{};
        bool representable = true;
        for (int id=0; id<256; ++id) {
            if (!isSpawnBiomeTarget(mc,id)) continue;
            if (id>=192 || (id>=64 && id<128)) { representable = false; break; }
            required[(id>=128 ? 2 : 0)+(id&63)/32] |= 1u<<(id&31);
        }
        Range square{1,result.spawn.x+low,result.spawn.z+low,side,side,63,1};
        bool possible;
        if (representable && cudaMayContainBiomes(g,square,required,possible) && !possible) {
            result.usedCuda = result.ruledOut = true;
            return true;
        }
        // Inclusion in a matches-only list must also be exact for survivors.
        if (precision == ClimatePrecision::Mixed) precision = ClimatePrecision::Exact;
    }
    for (int dz=low; dz<end; dz+=tile) {
        for (int dx=low; dx<end; dx+=tile) {
            Range r{1,result.spawn.x+dx,result.spawn.z+dz,
                    std::min(tile,end-dx),std::min(tile,end-dz),63,1};
            std::array<int,256> local;
            if (useCuda && cudaOverworldBiomeMinima(g,r,result.spawn,surface,precision,local.data())) {
                result.usedCuda = true;
                for (int id=0; id<256; ++id)
                    result.minSide[id] = std::min(result.minSide[id],local[id]);
                continue;
            }
            result.usedCpu = true;
            if (!collectCpuMinima(g,r,surface,result,cache)) return false;
        }
    }
    return true;
}
