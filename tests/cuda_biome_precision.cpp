// Differential checks over signed seeds, map edges, alternate generators and
// the per-version biome trees. The checked mode must agree at every block.
#include "src/spawnbiomes.h"
#include <QCoreApplication>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

static uint64_t state = UINT64_C(0xd1b54a32d192ed03);
static uint64_t randomBits()
{
    state ^= state >> 12; state ^= state << 25; state ^= state >> 27;
    return state * UINT64_C(2685821657736338717);
}

// Actual 1:4 source cells where the approximate mode crossed a boundary.
// Keeping the original FP32 result here exercises both independent modes.
static bool boundaryCases()
{
    struct Case { int64_t seed; int x,y,z,approximate,expected; };
    const Case cases[] = {
        {616350819744582501LL,7480239,15,7082638,river,taiga},
        {6220315447181277588LL,-6295889,15,4385596,snowy_taiga,snowy_plains},
        {-2082455804206761620LL,-6920898,50,-4728124,snowy_plains,ice_spikes}
    };
    std::vector<int> ids(64*64);
    for (const Case &c : cases) {
        Generator g;
        setupGenerator(&g,MC_26_3,0);
        applySeed(&g,DIM_OVERWORLD,uint64_t(c.seed));
        Range r{4,c.x,c.z,64,64,c.y,1};
        if (getBiomeAt(&g,4,c.x,c.y,c.z)!=c.expected) return false;
        for (auto p : {ClimatePrecision::Mixed,ClimatePrecision::Checked,ClimatePrecision::Exact}) {
            int expected = p==ClimatePrecision::Mixed ? c.approximate : c.expected;
            if (!cudaOverworldBiomeTile(g,r,ids.data(),p) || ids[0]!=expected) return false;
        }
    }
    return true;
}

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    setViewerCudaEnabled(true);
    if (!boundaryCases()) return 5;
    setViewerCudaPrecisionStats(true);
    uint64_t total = 0, surfaces = 0, mixedIds = 0, mixedHeights = 0;
    int heightDelta = 0;
    for (int mc : {MC_1_18,MC_1_19_2,MC_1_19_4,MC_1_20_6,MC_1_21_4,MC_1_21_5,MC_26_2,MC_26_3}) {
        for (int trial=0; trial<40; ++trial) {
            Generator g;
            setupGenerator(&g,mc,trial%2 ? LARGE_BIOMES : 0);
            applySeed(&g,DIM_OVERWORLD,randomBits());
            int x = int(randomBits()%59980001)-29990000, z = int(randomBits()%59980001)-29990000;
            if (trial%5==0) { x = 29990303; z = -29998411; }
            int width=trial%8==0 ? 1 : 131, height=trial%8==0 ? 4097 : 117;
            for (int mode=0; mode<3; ++mode) {
                int scale=mode==1 ? 4 : 1, y=int(randomBits()%384)-64;
                Range r{scale,x/scale,z/scale,width,height,scale==4 ? y>>2 : y,1};
                bool surface=mode==2;
                int n=width*height;
                std::vector<int> cpu(getMinCacheSize(&g,scale,width,1,height)), cy(n);
                std::vector<int> gpu(cpu.size()),gy(n);
                if (surface ? !genEstimatedSurface(g,r,cpu.data(),cy.data()) : genBiomes(&g,cpu.data(),r)!=0)
                    return 1;
                for (auto p : {ClimatePrecision::Exact,ClimatePrecision::Mixed,ClimatePrecision::Checked}) {
                    bool ok=surface ? cudaOverworldSurfaceTile(g,r,gpu.data(),gy.data(),p) :
                                      cudaOverworldBiomeTile(g,r,gpu.data(),p);
                    if (!ok) return 2;
                    for (int i=0; i<n; ++i) {
                        bool id=cpu[i]!=gpu[i], h=surface && cy[i]!=gy[i];
                        if (p==ClimatePrecision::Mixed) {
                            mixedIds+=id; mixedHeights+=h;
                            if (h) heightDelta=std::max(heightDelta,std::abs(cy[i]-gy[i]));
                        } else if (id || h) {
                            std::printf("Mismatch mode=%d mc=%d seed=%llu scale=%d x=%d z=%d ids=%d/%d y=%d/%d\n",
                                int(p),mc,(unsigned long long)g.seed,scale,r.x+i%width,r.z+i/width,
                                cpu[i],gpu[i],cy[i],gy[i]);
                            return 3;
                        }
                    }
                }
                if (surface) {
                    // Independently compare the fallback generator with individual Viewer queries.
                    for (int i=0; i<n; i+=101) {
                        int bx=r.x+i%width,bz=r.z+i/width;
                        float estimate;
                        if (mapApproxHeight(&estimate,nullptr,&g,nullptr,bx>>2,bz>>2,1,1) ||
                            int(std::floor(estimate))!=cy[i] || getBiomeAt(&g,1,bx,cy[i],bz)!=cpu[i]) return 4;
                    }
                    surfaces+=n;
                }
                total+=n;
            }
        }
    }
    auto stats=viewerCudaPrecisionStats();
    std::printf("compared=%llu surface_heights=%llu mixed_id_diff=%llu mixed_height_diff=%llu "
        "max_mixed_height_delta=%d exact_errors=0 checked_errors=0 checked_columns=%llu refinements=%llu\n",
        (unsigned long long)total,(unsigned long long)surfaces,(unsigned long long)mixedIds,
        (unsigned long long)mixedHeights,heightDelta,(unsigned long long)stats.columns,
        (unsigned long long)stats.recomputed);
    return 0;
}
