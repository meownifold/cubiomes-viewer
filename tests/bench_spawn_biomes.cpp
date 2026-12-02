// End-to-end benchmark of the viewer's CPU and CUDA biome tile paths.
// Use --compare-precision to time all three modes in six balanced orders.
#include "src/viewercuda.h"
#include "src/spawnbiomes.h"
#include "cubiomes/util.h"
#include <QCoreApplication>
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <future>
#include <cstdio>
#include <cstdlib>
#include <vector>

using Clock = std::chrono::steady_clock;
constexpr int side = 3072, tile = 512, y = 63, mc = MC_26_3;

bool target(int id)
{
    return isSpawnBiomeTarget(mc,id);
}

struct Scan {
    Pos spawn;
    std::array<int, 256> nearest, minSide;
    double seconds;
};

// QWorld::estimateSurface uses floor(mapApproxHeight(x >> 2, z >> 2)).
// Cache climate samples by their selected quart cell on both backends.
static void surfaceTile(Generator &g, Range r, int *ids, bool gpu, int *returnedHeights = nullptr,
                        ClimatePrecision precision = ClimatePrecision::Exact)
{
    if (gpu) {
        if (!cudaOverworldSurfaceTile(g,r,ids,returnedHeights,precision)) std::exit(2);
        return;
    }
    int qx = r.x >> 2, qz = r.z >> 2;
    int qw = ((r.x + tile-1) >> 2) - qx + 1;
    int qh = ((r.z + tile-1) >> 2) - qz + 1;
    std::vector<float> estimates(qw*qh);
    if (mapApproxHeight(estimates.data(), nullptr, &g, nullptr, qx, qz, qw, qh)) std::exit(4);
    std::vector<int> heights(tile*tile), indices(tile*tile);
    for (int z=0; z<tile; ++z)
        for (int x=0; x<tile; ++x)
            heights[z*tile+x] = (int)std::floor(estimates[(((r.z+z)>>2)-qz)*qw+((r.x+x)>>2)-qx]);
    auto bounds = std::minmax_element(heights.begin(), heights.end());
    Range src = getVoronoiSrcRange(r);
    int low = (*bounds.first-2) >> 2, high = ((*bounds.second-2) >> 2)+1;
    if (returnedHeights) std::copy(heights.begin(),heights.end(),returnedHeights);
    for (int i=0; i<tile*tile; ++i) {
            int x,y4,z;
            voronoiAccess3D(g.sha,r.x+i%tile,heights[i],r.z+i/tile,&x,&y4,&z);
            indices[i] = ((y4-low)*src.sz+z-src.z)*src.sx+x-src.x;
    }
    std::vector<int> biomes((high-low+1)*src.sz*src.sx,-1);
    for (int i=0; i<tile*tile; ++i) {
        int idx = indices[i];
        int &id = biomes.at(idx);
        if (id == -1)
            id = sampleBiomeNoise(&g.bn,nullptr,src.x+idx%src.sx,
                low+idx/(src.sx*src.sz),src.z+(idx/src.sx)%src.sz,nullptr,0);
        ids[i] = id;
    }
}

Scan scan(uint64_t seed, bool gpu, bool surface, ClimatePrecision precision)
{
    const auto start = Clock::now();
    Scan result;
    SpawnBiomeResult scan;
    if (!scanSpawnBiomes(seed,mc,side,surface,gpu,precision,scan) || (gpu && scan.usedCpu)) {
        std::fprintf(stderr,"Scan failed or the requested GPU path fell back to CPU\n");
        std::exit(2);
    }
    result.spawn = scan.spawn;
    result.minSide = scan.minSide;
    for (int id=0; id<256; ++id)
        result.nearest[id] = result.minSide[id]==INT_MAX ? INT_MAX : result.minSide[id]/2;
    result.seconds = std::chrono::duration<double>(Clock::now()-start).count();
    return result;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    setViewerCudaEnabled(true);
    // Exclude one-time CUDA driver initialization / PTX JIT from steady-state timings.
    Generator g;
    setupGenerator(&g, mc, 0);
    applySeed(&g, DIM_OVERWORLD, 0);
    Range warm{1, 0, 0, 64, 64, y, 1};
    std::vector<int> cache(getMinCacheSize(&g, 1, 64, 1, 64));
    const auto init = Clock::now();
    if (genBiomes(&g, cache.data(), warm) || !cudaOverworldBiomeTile(g,warm,cache.data()))
        return 2;
    std::printf("warmup %.3f s\n", std::chrono::duration<double>(Clock::now()-init).count());
    std::vector<uint64_t> seeds;
    bool surface = false, parallel = false, verify = false, comparePrecision = false;
    bool compareQueue = false;
    ClimatePrecision precision = ClimatePrecision::Exact;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i],"--surface")) { surface = true; continue; }
        if (!std::strcmp(argv[i],"--fp32")) { precision = ClimatePrecision::Mixed; continue; }
        if (!std::strcmp(argv[i],"--checked")) { precision = ClimatePrecision::Checked; continue; }
        if (!std::strcmp(argv[i],"--queued")) { precision = ClimatePrecision::Queued; continue; }
        if (!std::strcmp(argv[i],"--compare-queue")) { compareQueue = true; continue; }
        if (!std::strcmp(argv[i],"--parallel")) { parallel = true; continue; }
        if (!std::strcmp(argv[i],"--verify")) { verify = true; continue; }
        if (!std::strcmp(argv[i],"--compare-precision")) { comparePrecision = true; continue; }
        bool ok = false;
        auto seed = QString::fromLatin1(argv[i]).toLongLong(&ok);
        if (!ok) return 1;
        seeds.push_back(seed);
    }
    if (surface) std::puts("Surface uses Viewer Y~ (floor, 4x4).");
    if (seeds.empty()) seeds = {0,1,2,3,4,5};
    if (compareQueue && !verify) {
        constexpr int repeats=12;
        constexpr ClimatePrecision modes[]={ClimatePrecision::Checked,ClimatePrecision::Queued};
        for (auto p : modes) scan(seeds.front(),true,surface,p);
        std::vector<Scan> first(seeds.size());
        for (int round=0; round<6; ++round) {
            for (int pass=0; pass<2; ++pass) {
                int mode=(round+pass)%2;
                auto epochMs=[] { return std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count(); };
                auto begin=epochMs();
                auto start=Clock::now();
                for (int repeat=0; repeat<repeats; ++repeat) for (size_t i=0; i<seeds.size(); ++i) {
                    Scan result=scan(seeds[i],true,surface,modes[mode]);
                    if (!pass) first[i]=result;
                    else if (result.minSide!=first[i].minSide || result.spawn.x!=first[i].spawn.x ||
                             result.spawn.z!=first[i].spawn.z) return 3;
                }
                double seconds=std::chrono::duration<double>(Clock::now()-start).count();
                std::printf("round=%d mode=%s repeats=%d seconds=%.6f start_ms=%lld end_ms=%lld\n",
                    round, mode?"queued":"checked",repeats,seconds,(long long)begin,(long long)epochMs());
                std::fflush(stdout);
            }
        }
        return 0;
    }
    if (comparePrecision) {
        int workers = parallel ? std::min(6,int(seeds.size())) : 1;
        std::vector<Scan> results[3];
        for (auto &list : results) list.resize(seeds.size());
        auto epochMs = [] {
            return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        };
        for (int round=0; round<6; ++round) {
            for (int j=0; j<3; ++j) {
                int mode = ((round%2 ? 2-j : j)+round/2)%3;
                const auto p = static_cast<ClimatePrecision>(mode);
                long long begin = epochMs();
                auto start = Clock::now();
                auto work = [&](int w) {
                    for (size_t i=w; i<seeds.size(); i+=workers) results[mode][i]=scan(seeds[i],true,surface,p);
                };
                std::vector<std::future<void>> jobs;
                for (int w=1; w<workers; ++w) jobs.push_back(std::async(std::launch::async,work,w));
                work(0);
                for (auto &job : jobs) job.get();
                double secs = std::chrono::duration<double>(Clock::now()-start).count();
                std::printf("round=%d mode=%s workers=%d seconds=%.6f start_ms=%lld end_ms=%lld\n",
                            round,mode==2?"checked":mode==1?"mixed":"exact",workers,secs,begin,epochMs());
                std::fflush(stdout);
            }
            int lost=0,extra=0,maxRadiusDelta=0,maxSideDelta=0;
            for (size_t i=0; i<seeds.size(); ++i) {
                if (results[2][i].minSide != results[0][i].minSide) return 3;
                for (int id=0; id<256; ++id) {
                    if (!target(id)) continue;
                    int a=results[0][i].minSide[id], b=results[1][i].minSide[id];
                    if (a==INT_MAX || b==INT_MAX) {
                        lost+=a!=INT_MAX; extra+=b!=INT_MAX;
                    } else {
                        maxRadiusDelta=std::max(maxRadiusDelta,std::abs(a/2-b/2));
                        maxSideDelta=std::max(maxSideDelta,std::abs(a-b));
                    }
                }
            }
            std::printf("lost=%d extra=%d max_radius_delta=%d max_side_delta=%d\n",
                        lost,extra,maxRadiusDelta,maxSideDelta);
        }
        return 0;
    }
    if (verify) {
        if (compareQueue) precision=ClimatePrecision::Queued;
        if (precision == ClimatePrecision::Checked || precision == ClimatePrecision::Queued)
            setViewerCudaPrecisionStats(true);
        Range r{1,0,0,tile,tile,y,1};
        std::vector<int> cpu(getMinCacheSize(&g,1,tile,1,tile)), gpu(cpu.size());
        std::vector<int> cpuY(tile*tile), gpuY(tile*tile);
        std::vector<std::array<int,256>> minima;
        uint64_t biomeDiff = 0, heightDiff = 0;
        int maxDeltaY = 0;
        for (auto seed : seeds) {
            minima.emplace_back();
            auto &nearest = minima.back();
            nearest.fill(INT_MAX);
            applySeed(&g,DIM_OVERWORLD,seed);
            Pos spawn = getSpawn(&g);
            for (int dz=-side/2; dz<side/2; dz+=tile)
                for (int dx=-side/2; dx<side/2; dx+=tile) {
                    r.x=spawn.x+dx; r.z=spawn.z+dz;
                    if (surface) {
                        surfaceTile(g,r,cpu.data(),compareQueue,cpuY.data(),ClimatePrecision::Checked);
                        surfaceTile(g,r,gpu.data(),true,gpuY.data(),precision);
                    } else {
                        bool ok=compareQueue ? cudaOverworldBiomeTile(g,r,cpu.data(),ClimatePrecision::Checked)
                                             : genBiomes(&g,cpu.data(),r)==0;
                        if (!ok || !cudaOverworldBiomeTile(g,r,gpu.data(),precision)) return 2;
                    }
                    for (int i=0; i<tile*tile; ++i) {
                        int x=dx+i%tile, z=dz+i/tile;
                        int length=std::max(-2*std::min(x,z),2*std::max(x,z)+1);
                        nearest.at(gpu[i])=std::min(nearest.at(gpu[i]),length);
                        if (cpu[i]!=gpu[i] || (surface && cpuY[i]!=gpuY[i])) {
                            if (precision == ClimatePrecision::Mixed) {
                                biomeDiff += cpu[i]!=gpu[i];
                                heightDiff += surface && cpuY[i]!=gpuY[i];
                                if (surface) maxDeltaY = std::max(maxDeltaY,std::abs(cpuY[i]-gpuY[i]));
                                continue;
                            }
                            std::fprintf(stderr,"Mismatch seed=%lld x=%d z=%d ids=%d/%d heights=%d/%d\n",
                                (long long)seed,r.x+i%tile,r.z+i/tile,cpu[i],gpu[i],cpuY[i],gpuY[i]);
                            return 3;
                        }
                    }
                }
            std::printf("Compared %lld (%d blocks)\n",(long long)seed,side*side);
        }
        std::printf("biome_differences=%llu height_differences=%llu max_height_delta=%d\n",
                    (unsigned long long)biomeDiff,(unsigned long long)heightDiff,maxDeltaY);
        if (precision == ClimatePrecision::Checked || precision == ClimatePrecision::Queued) {
            auto stats = viewerCudaPrecisionStats();
            std::printf("columns=%llu recomputed=%llu\n",
                (unsigned long long)stats.columns,(unsigned long long)stats.recomputed);
        }
        for (size_t i=0; i<seeds.size(); ++i)
            if (scan(seeds[i],true,surface,precision).minSide!=minima[i]) return 5;
        std::puts("Per-biome minimum widths matched exhaustive block results.");
        return 0;
    }
    if (parallel) {
        const int workers = std::min((int)seeds.size(), 6);
        std::vector<Scan> reference(seeds.size()), accelerated(seeds.size());
        double wall[2];
        for (int gpu = 0; gpu < 2; ++gpu) {
            const auto start = Clock::now();
            std::vector<std::future<void>> jobs;
            for (int w=0; w<workers; ++w)
                jobs.push_back(std::async(std::launch::async, [&,w,gpu] {
                    for (size_t i=w; i<seeds.size(); i+=workers)
                        (gpu ? accelerated : reference)[i] = scan(seeds[i],gpu,surface,precision);
                }));
            for (auto &job : jobs) job.get();
            wall[gpu] = std::chrono::duration<double>(Clock::now()-start).count();
        }
        for (size_t i=0; i<seeds.size(); ++i)
            if (reference[i].nearest != accelerated[i].nearest ||
                reference[i].minSide != accelerated[i].minSide) return 3;
        std::printf("workers=%d total cpu=%.4f gpu=%.4f ratio=%.4f\n",
            workers,wall[0],wall[1],wall[0]/wall[1]);
        return 0;
    }
    double cpuTotal = 0, gpuTotal = 0;
    for (size_t i = 0; i < seeds.size(); ++i) {
        bool firstGpu = i % 2;
        Scan first = scan(seeds[i],firstGpu,surface,precision), second = scan(seeds[i],!firstGpu,surface,precision);
        if (first.spawn.x != second.spawn.x || first.spawn.z != second.spawn.z ||
            first.nearest != second.nearest || first.minSide != second.minSide)
            return 3;
        double cpu = firstGpu ? second.seconds : first.seconds, gpu = firstGpu ? first.seconds : second.seconds;
        cpuTotal += cpu;
        gpuTotal += gpu;
        int n = 0, found = 0, radius = 0, length = 0;
        std::printf("seed=%lld spawn=%d,%d cpu=%.4f gpu=%.4f missing=", (long long)seeds[i],
                    first.spawn.x, first.spawn.z, cpu, gpu);
        for (int id = 0; id < 256; ++id) {
            if (!target(id)) continue;
            ++n;
            if (first.nearest[id] == INT_MAX) {
                std::printf("%s,", biome2str(mc,id));
                continue;
            }
            ++found;
            radius = std::max(radius,first.nearest[id]);
            length = std::max(length,first.minSide[id]);
        }
        std::printf(" coverage=%d/%d", found,n);
        if (n == found) {
            std::printf(" radius=%d minSide=%d limiting=",radius,length);
            for (int id = 0; id < 256; ++id)
                if (target(id) && first.nearest[id] == radius)
                    std::printf("%s,",biome2str(mc,id));
        }
        std::puts("");
        std::fflush(stdout);
    }
    std::printf("total cpu=%.4f gpu=%.4f ratio=%.4f\n",cpuTotal,gpuTotal,cpuTotal/gpuTotal);
    return 0;
}
