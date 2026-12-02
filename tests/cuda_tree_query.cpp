// Compare GPU lookups directly to cubiomes, including inclusive endpoints and
// exact distance ties that are hard to produce by sampling world coordinates.
#include "src/cuda_biometree.h"
#include "src/viewercuda.h"
#include <QCoreApplication>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using Point = std::array<int,6>;

static size_t compare(int mc)
{
    const HostTree &src = biomeTree(mc);
    auto header = src.header;
    auto lut = projectBiomeTree(header,src.nodes);
    if (!header.lutSize) std::abort();
    const size_t pairs = 8+sizeof(header)+header.count*sizeof(uint64_t);
    const size_t bins = pairs+lut.pairs.size()*sizeof(uint32_t);
    const unsigned offset = unsigned((bins+lut.bins.size()+7)&~size_t(7));
    const int batch = 65536;
    std::vector<uint8_t> data(offset+batch*sizeof(Point));
    std::memcpy(data.data(),&offset,sizeof(offset));
    std::memcpy(data.data()+8,&header,sizeof(header));
    std::memcpy(data.data()+8+sizeof(header),src.nodes,header.count*sizeof(uint64_t));
    std::memcpy(data.data()+pairs,lut.pairs.data(),lut.pairs.size()*sizeof(uint32_t));
    std::memcpy(data.data()+bins,lut.bins.data(),lut.bins.size());
    std::vector<Point> points;
    std::vector<int> ids(batch);
    size_t tested = 0;
    auto flush = [&] {
        int n = int(points.size());
        if (!n) return;
        std::memcpy(data.data()+offset,points.data(),n*sizeof(Point));
        if (!viewerCudaRun("testClimatePoints",n,&n,data.data(),offset+n*sizeof(Point),ids.data(),n*sizeof(int)))
            std::exit(2);
        for (int i=0; i<n; ++i) {
            uint64_t np[6];
            for (int a=0; a<6; ++a) np[a] = uint64_t(int64_t(points[i][a]));
            int ref = climateToBiome(mc,np,nullptr);
            if (ref != ids[i]) {
                std::printf("MC %d CPU=%d GPU=%d lut=%d at",mc,ref,ids[i],header.lutSize);
                for (int x : points[i]) std::printf(" %d",x);
                std::printf("\n");
                std::exit(3);
            }
        }
        tested += n;
        points.clear();
    };
    auto add = [&](const Point &point) {
        points.push_back(point);
        if (points.size() == batch) flush();
    };

    std::array<std::vector<int>,5> representatives;
    for (int a=0; a<5; ++a) {
        const auto &axis = header.axis[a];
        representatives[a].resize(axis.bins);
        for (int x=axis.lo; x<=axis.hi; ++x)
            representatives[a][lut.bins[axis.offset+x-axis.lo]] = x;
    }
    for (int key=0; key<header.lutSize; ++key) {
        Point p{};
        int suffix = key;
        for (int a=4; a>=0; --a) {
            int n = header.axis[a].bins;
            p[a==4 ? 5 : a] = representatives[a][suffix%n];
            suffix /= n;
        }
        for (int depth : {0,5000,10000}) { p[4]=depth; add(p); }
    }

    uint32_t state = 1234567;
    auto random = [&] { state = state*1664525u+1013904223u; return state; };
    for (int i=0; i<100000; ++i) {
        Point p;
        for (int &x : p) x = int(random()%160001u)-80000;
        add(p);
    }
    flush();
    // Force a fallback and compare the original device traversal too.
    header.lutSize = 0;
    std::memcpy(data.data()+8,&header,sizeof(header));
    for (int i=0; i<4096; ++i) {
        Point p;
        for (int &x : p) x = int(random()%32001u)-16000;
        add(p);
    }
    flush();
    return tested;
}

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    setViewerCudaEnabled(true);
    for (int mc : {MC_1_18,MC_1_19_2,MC_1_19_4,MC_1_20_6,MC_1_21_4,MC_1_21_5,MC_26_2,MC_26_3}) {
        if (argc == 2 && std::atoi(argv[1]) != mc) continue;
        std::printf("MC=%d matched %zu climate points\n",mc,compare(mc));
        std::fflush(stdout);
    }
}
