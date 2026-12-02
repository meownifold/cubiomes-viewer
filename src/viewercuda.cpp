#include "viewercuda.h"
#include "cuda_structures.cuh"
#include "cuda_voronoi.cuh"
#include "cuda_climate.cuh"
#include "cuda_overworld.cuh"
#include "cuda_biometree.h"
#include "cuda_checked.cuh"
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QMutex>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <climits>
#include <vector>

#if (defined(Q_OS_WIN) || defined(Q_OS_LINUX)) && QT_POINTER_SIZE == 8 && QT_CONFIG(library)
#define VIEWER_CUDA_DRIVER 1
#include <QLibrary>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
#endif

namespace {
std::atomic_bool requested{false};
std::atomic_bool failed{false};
std::atomic_bool active{false};
std::atomic<ClimatePrecision> mapPrecision{ClimatePrecision::Exact};

#ifdef VIEWER_CUDA_DRIVER
// The 64-bit CUDA Driver ABI. Resolve it lazily so CPU-only builds and
// installations have no CUDA SDK or driver dependency.
using Handle = void *;
using DevicePtr = unsigned long long;
struct Driver {
    QMutex lock;
    QLibrary library;
    int (*init)(unsigned) = nullptr;
    int (*deviceGet)(int *, int) = nullptr;
    int (*deviceAttribute)(int *, int, int) = nullptr;
    int (*retain)(Handle *, int) = nullptr;
    int (*release)(int) = nullptr;
    int (*push)(Handle) = nullptr;
    int (*pop)(Handle *) = nullptr;
    int (*loadModule)(Handle *, const void *) = nullptr;
    int (*unloadModule)(Handle) = nullptr;
    int (*findKernel)(Handle *, Handle, const char *) = nullptr;
    int (*alloc)(DevicePtr *, size_t) = nullptr;
    int (*freeMem)(DevicePtr) = nullptr;
    int (*upload)(DevicePtr, const void *, size_t) = nullptr;
    int (*download)(void *, DevicePtr, size_t) = nullptr;
    int (*fill32)(DevicePtr, unsigned, size_t) = nullptr;
    int (*launch)(Handle, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                  unsigned, Handle, void **, void **) = nullptr;
    int device = 0;
    Handle context = nullptr, module = nullptr;
    DevicePtr input = 0, output = 0;
    size_t inputCapacity = 0, outputCapacity = 0;
    std::vector<unsigned char> uploadedModel;
    DevicePtr columns = 0, tree = 0, envelopes = 0, counter = 0;
    DevicePtr queue = 0;
    size_t queueCapacity = 0;
    size_t columnCapacity = 0, treeCapacity = 0, envelopeCapacity = 0, counterCapacity = 0;
    const HostTree *loadedTree = nullptr;
    bool collectStats = false;
    CudaPrecisionStats stats{};

    bool check(int code, const char *operation)
    {
        if (code == 0) return true;
        qWarning("CUDA %s failed (%d). Continuing the scan on CPU.", operation, code);
        return false;
    }

    bool initialize()
    {
#ifdef Q_OS_WIN
        wchar_t dir[MAX_PATH];
        unsigned int len = GetSystemDirectoryW(dir, MAX_PATH);
        if (!len || len >= MAX_PATH) return false;
        library.setFileName(QString::fromWCharArray(dir, len) + "/nvcuda.dll");
#else
        library.setFileName(QStringLiteral("libcuda.so.1"));
#endif
        if (!library.load())
        {
            qWarning() << "CUDA driver unavailable:" << library.errorString();
            return false;
        }
#define BIND(member, symbol) \
        member = reinterpret_cast<decltype(member)>(library.resolve(symbol)); \
        if (!member) { qWarning("Missing CUDA driver entry %s", symbol); return false; }
        BIND(init, "cuInit");
        BIND(deviceGet, "cuDeviceGet");
        BIND(deviceAttribute, "cuDeviceGetAttribute");
        BIND(retain, "cuDevicePrimaryCtxRetain");
        BIND(release, "cuDevicePrimaryCtxRelease_v2");
        BIND(push, "cuCtxPushCurrent_v2");
        BIND(pop, "cuCtxPopCurrent_v2");
        BIND(loadModule, "cuModuleLoadData");
        BIND(unloadModule, "cuModuleUnload");
        BIND(findKernel, "cuModuleGetFunction");
        BIND(alloc, "cuMemAlloc_v2");
        BIND(freeMem, "cuMemFree_v2");
        BIND(upload, "cuMemcpyHtoD_v2");
        BIND(download, "cuMemcpyDtoH_v2");
        BIND(fill32, "cuMemsetD32_v2");
        BIND(launch, "cuLaunchKernel");
#undef BIND
        if (!check(init(0), "initialization") ||
            !check(deviceGet(&device, 0), "device selection") ||
            !check(retain(&context, device), "context creation") ||
            !check(push(context), "context activation"))
            return false;
        bool ok = loadKernels();
        Handle previous;
        return check(pop(&previous), "context pop") && ok;
    }

    bool loadKernels()
    {
        QString base = QCoreApplication::applicationDirPath() + "/viewer-scan";
        int major, minor;
        // CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR / MINOR in the driver ABI.
        if (deviceAttribute(&major,75,device) == 0 && deviceAttribute(&minor,76,device) == 0) {
            QFile native(base+QString("-sm%1%2.cubin").arg(major).arg(minor));
            if (native.open(QIODevice::ReadOnly)) {
                QByteArray binary = native.readAll();
                if (loadCompatible(binary))
                    return true;
                qWarning() << "Could not load native CUDA module, trying PTX:" << native.fileName();
            }
        }
        QFile file(base+".ptx");
        if (!file.open(QIODevice::ReadOnly)) {
            qWarning() << "Could not open CUDA kernels:" << file.fileName();
            return false;
        }
        QByteArray ptx = file.readAll();
        return loadCompatible(ptx);
    }

    bool loadCompatible(const QByteArray &image)
    {
        Handle candidate = nullptr, function = nullptr;
        if (image.isEmpty()) return false;
        int err = loadModule(&candidate,image.constData());
        if (!err) {
            err = findKernel(&function,candidate,VIEWER_CUDA_STRING(VIEWER_CLIMATE_KERNEL));
            if (!err) { module = candidate; return true; }
            unloadModule(candidate);
        }
        qWarning("CUDA module could not load or has an incompatible kernel ABI (%d).",err);
        return false;
    }

    bool reserve(DevicePtr &buffer, size_t &capacity, size_t bytes)
    {
        if (bytes <= capacity) return true;
        if (buffer && !check(freeMem(buffer), "buffer release")) return false;
        buffer = 0;
        capacity = 0;
        if (!check(alloc(&buffer, bytes), "buffer allocation")) return false;
        capacity = bytes;
        return true;
    }

    bool dispatch(const char *entry, unsigned n, void **args)
    {
        Handle function = nullptr;
        return check(findKernel(&function, module, entry), entry) &&
            check(launch(function, 1+(n-1)/128, 1, 1, 128, 1, 1, 0, nullptr, args, nullptr), entry);
    }

    bool sampleQueued(cuda_overworld::Tile &tile,unsigned n)
    {
        if (!reserve(queue,queueCapacity,(size_t(n)+2)*sizeof(unsigned)) ||
            !check(fill32(queue,0,2),"clear refinement queue")) return false;
        if (tile.surface && !reserve(envelopes,envelopeCapacity,n*sizeof(cuda_checked::Envelope))) return false;
        int batch=0;
        void *sample[] = {&tile,&input,&tree,&columns,&envelopes,&queue};
        void *boundaries[] = {&tile,&tree,&columns,&envelopes,&queue};
        void *refine[] = {&tile,&input,&columns,&queue,&batch};
        unsigned threads=std::min(n,16384u);
        if (!dispatch("viewerQueueColumns",n,sample) ||
            !dispatch("viewerRefineQueue",threads,refine)) return false;
        if (tile.surface) {
            batch=1;
            if (!dispatch("viewerQueueBoundaries",n,boundaries) ||
                !dispatch("viewerRefineQueue",threads,refine)) return false;
        }
        if (collectStats) {
            unsigned counts[2];
            if (!check(download(counts,queue,sizeof(counts)),"refinement queue counts")) return false;
            stats.columns+=n;
            stats.recomputed+=counts[0]+counts[1];
        }
        return true;
    }

    bool classify(cuda_overworld::Tile &tile, const HostTree &table)
    {
        if (loadedTree != &table) {
            auto header = table.header;
            auto projection = projectBiomeTree(header,table.nodes);
            size_t nodeBytes = table.header.count*sizeof(uint64_t);
            size_t pairOffset = sizeof(header)+nodeBytes;
            size_t pairBytes = projection.pairs.size()*sizeof(uint32_t);
            if (!reserve(tree,treeCapacity,pairOffset+pairBytes+projection.bins.size()) ||
                !check(upload(tree,&header,sizeof(header)), "tree header") ||
                !check(upload(tree+sizeof(header),table.nodes,nodeBytes), "tree nodes"))
                return false;
            if (pairBytes && (!check(upload(tree+pairOffset,projection.pairs.data(),pairBytes),"biome lookup") ||
                !check(upload(tree+pairOffset+pairBytes,projection.bins.data(),projection.bins.size()),"climate bins")))
                return false;
            loadedTree = &table;
        }
        unsigned n = tile.grid.srcWidth*tile.grid.srcHeight;
        if (tile.output == cuda_overworld::Tile::Potential) {
            void *args[] = {&tile,&input,&tree,&output};
            return check(fill32(output,0,4),"initialize possible biomes") &&
                dispatch("viewerPossibleBiomes",n,args);
        }
        void *sampleArgs[] = {&tile,&input,&columns};
        void *classifyArgs[] = {&tile,&tree,&columns};
        void *resolveArgs[] = {&tile,&tree,&columns,&output};
        if (!reserve(columns,columnCapacity,n*sizeof(cuda_overworld::Column))) return false;
        if (tile.precision == int(ClimatePrecision::Queued)) {
            if (!sampleQueued(tile,n)) return false;
        } else if (tile.precision == int(ClimatePrecision::Checked)) {
            if (!reserve(envelopes,envelopeCapacity,n*sizeof(cuda_checked::Envelope))) return false;
            if (collectStats && (!reserve(counter,counterCapacity,sizeof(unsigned)) ||
                                 !check(fill32(counter,0,1),"clear refinement counter"))) return false;
            DevicePtr statsPtr = collectStats ? counter : 0;
            void *checkedArgs[] = {&tile,&input,&columns,&envelopes,&statsPtr};
            void *boundaryArgs[] = {&tile,&input,&tree,&columns,&envelopes,&statsPtr};
            if (!dispatch("viewerCheckedColumns",n,checkedArgs) ||
                !dispatch("viewerCheckBoundaries",n,boundaryArgs)) return false;
            if (collectStats) {
                unsigned count;
                if (!check(download(&count,counter,sizeof(count)),"refinement counter")) return false;
                stats.columns += n;
                stats.recomputed += count;
            }
        } else if (!dispatch(tile.precision == int(ClimatePrecision::Mixed) ?
                    "viewerClimateColumnsMixed" : VIEWER_CUDA_STRING(VIEWER_CLIMATE_KERNEL),n,sampleArgs)) {
            return false;
        }
        if (tile.quart)
            return dispatch("viewerQuartBiomes",n,resolveArgs);
        if (!dispatch("viewerClassifyColumns",n,classifyArgs)) return false;
        unsigned patches = cuda_overworld::patchGrid(tile).count;
        if (tile.output == cuda_overworld::Tile::Blocks)
            return dispatch("viewerResolveBiomes",patches,resolveArgs);
        return check(fill32(output,cuda_overworld::absent,256),"initialize biome minima") &&
            dispatch("viewerNearestBiomes",patches,resolveArgs);
    }

    bool run(const char *entry, unsigned n, void *params, const void *src,
            size_t srcBytes, void *dst, size_t dstBytes, const HostTree *table = nullptr,
            int *heights = nullptr)
    {
        if (!module && !initialize()) return false;
        if (!check(push(context), "context activation")) return false;
        DevicePtr srcPtr = 0;
        void *args[] = {params, &srcPtr, &output};
        bool ok = reserve(input, inputCapacity, srcBytes)
            && reserve(output, outputCapacity, heights ? dstBytes*2 : dstBytes);
        if (ok && srcBytes)
        {
            srcPtr = input;
            if (!table || uploadedModel.size()!=srcBytes ||
                std::memcmp(src,uploadedModel.data(),srcBytes)!=0) {
                ok = check(upload(input, src, srcBytes), "upload");
                if (ok && table) {
                    const auto *bytes = static_cast<const unsigned char*>(src);
                    uploadedModel.assign(bytes,bytes+srcBytes);
                } else {
                    uploadedModel.clear();
                }
            }
        }
        if (ok) ok = table ? classify(*static_cast<cuda_overworld::Tile*>(params),*table)
                           : dispatch(entry,n,args);
        if (ok) ok = check(download(dst, output, dstBytes), "result transfer");
        if (ok && heights) ok = check(download(heights,output+dstBytes,dstBytes),"surface heights");
        Handle previous;
        return check(pop(&previous), "context pop") && ok;
    }

    void close()
    {
        if (context)
        {
            if (push(context) == 0)
            {
                if (input) freeMem(input);
                if (output) freeMem(output);
                if (tree) freeMem(tree);
                if (columns) freeMem(columns);
                if (envelopes) freeMem(envelopes);
                if (counter) freeMem(counter);
                if (queue) freeMem(queue);
                if (module) unloadModule(module);
                Handle previous;
                pop(&previous);
            }
            release(device);
        }
        context = module = nullptr;
        input = output = 0;
        inputCapacity = outputCapacity = 0;
        uploadedModel.clear();
        tree = columns = 0;
        treeCapacity = columnCapacity = 0;
        envelopes = counter = 0;
        queue = 0;
        queueCapacity = 0;
        envelopeCapacity = counterCapacity = 0;
        loadedTree = nullptr;
        active = false;
    }
    ~Driver() { close(); }
};

Driver &driver()
{
    static Driver instance;
    return instance;
}
#endif

cuda_structures::Config placementConfig(const StructureConfig &sc)
{
    int kind = cuda_structures::Uniform;
    if (sc.structType == Treasure) kind = cuda_structures::BuriedTreasure;
    if (sc.structType == Monument || sc.structType == Mansion) kind = cuda_structures::Triangular;
    return {sc.salt, sc.regionSize, sc.chunkRange, kind};
}
}

void setViewerCudaEnabled(bool enabled)
{
#ifdef VIEWER_CUDA_DRIVER
    auto &d = driver();
    QMutexLocker guard(&d.lock);
    if (!enabled) d.close();
#endif
    failed = false;
    requested = enabled;
}

bool viewerCudaEnabled()
{
#ifdef VIEWER_CUDA_DRIVER
    return requested && !failed;
#else
    return false;
#endif
}

void setViewerMapPrecision(ClimatePrecision precision)
{
    mapPrecision = precision;
}

ClimatePrecision viewerMapPrecision()
{
    return mapPrecision.load();
}

void setViewerCudaPrecisionStats(bool enabled)
{
#ifdef VIEWER_CUDA_DRIVER
    auto &d = driver();
    QMutexLocker guard(&d.lock);
    d.stats = {};
    d.collectStats = enabled;
#else
    Q_UNUSED(enabled);
#endif
}

CudaPrecisionStats viewerCudaPrecisionStats()
{
#ifdef VIEWER_CUDA_DRIVER
    auto &d = driver();
    QMutexLocker guard(&d.lock);
    return d.stats;
#else
    return {};
#endif
}

const char *viewerCudaStatus()
{
#ifdef VIEWER_CUDA_DRIVER
    if (failed) return QT_TRANSLATE_NOOP("CudaScan", "using CPU after a CUDA error");
    if (active) return QT_TRANSLATE_NOOP("CudaScan", "active");
    return QT_TRANSLATE_NOOP("CudaScan", "waiting for a supported scan");
#else
    return QT_TRANSLATE_NOOP("CudaScan", "unavailable on this platform");
#endif
}

static bool runBatch(const char *entry, unsigned n, void *params, const void *src,
        size_t srcBytes, void *dst, size_t dstBytes, int mc, int *heights)
{
#ifdef VIEWER_CUDA_DRIVER
    if (!viewerCudaEnabled() || !n || !dstBytes) return false;
    auto &d = driver();
    QMutexLocker guard(&d.lock);
    if (!viewerCudaEnabled()) return false;
    if (d.run(entry, n, params, src, srcBytes, dst, dstBytes, mc ? &biomeTree(mc) : nullptr, heights))
    {
        if (!active.exchange(true)) qInfo("CUDA scan started (%s).", entry);
        return true;
    }
    failed = true;
    d.close();
#else
    Q_UNUSED(entry); Q_UNUSED(n); Q_UNUSED(params); Q_UNUSED(src);
    Q_UNUSED(srcBytes); Q_UNUSED(dst); Q_UNUSED(dstBytes); Q_UNUSED(mc); Q_UNUSED(heights);
#endif
    return false;
}

bool viewerCudaRun(const char *entry, unsigned n, void *params, const void *src,
        size_t srcBytes, void *dst, size_t dstBytes)
{
    return runBatch(entry,n,params,src,srcBytes,dst,dstBytes,0,nullptr);
}

bool cudaSupportsStructure(int type, int mc)
{
    // These getStructurePos() cases share the two placement algorithms, or
    // have the exact buried-treasure draw implemented by the kernel.
    switch (type)
    {
    case Feature: case Desert_Pyramid: case Jungle_Pyramid: case Swamp_Hut:
    case Igloo: case Village: case Ocean_Ruin: case Shipwreck: case Ruined_Portal:
    case Ruined_Portal_N: case Ancient_City: case Trail_Ruins: case Trial_Chambers:
    case Abandoned_Camp: case Monument: case Mansion: case Treasure:
        return true;
    case Fortress:
        return mc >= MC_1_18;
    default:
        return false;
    }
}

bool cudaStructureOffsets(uint64_t seed, const StructureConfig &sc, int rx,
        int rzBase, int rzOffset, int regionHeight, int count, unsigned short *offsets)
{
    cuda_structures::MapBatch p{seed, placementConfig(sc), rx, rzBase, rzOffset, regionHeight, count};
    return viewerCudaRun("viewerStructureRegions", count, &p, nullptr, 0, offsets, count * sizeof(*offsets));
}

bool cudaStructureSeedMask(const uint64_t *seeds, int n, const StructureConfig &sc,
        int x1, int z1, int x2, int z2, int minCount, unsigned char *mask)
{
    if (n <= 0 || sc.regionSize <= 0 || sc.chunkRange <= 0) return false;
    int span = sc.regionSize * 16;
    cuda_structures::ListBatch p{placementConfig(sc), x1, z1, x2, z2,
        floordiv(x1, span), floordiv(z1, span), floordiv(x2, span), floordiv(z2, span), minCount, n};
    return viewerCudaRun("viewerStructureSeeds", n, &p, seeds, n * sizeof(*seeds), mask, n);
}

namespace {
// Only nonconstant splines consume levels in the device evaluator.
bool validDepth(const Spline *sp, int remaining)
{
    if (sp->len == 1) return true;
    if (!remaining || sp->len < 2 || sp->len >= 12) return false;
    for (int i=0; i<sp->len; ++i)
        if (!validDepth(sp->val[i],remaining-1)) return false;
    return true;
}

bool packModel(const BiomeNoise &bn, cuda_overworld::Model &model)
{
    using namespace cuda_climate;
    static_assert(int(temperature) == NP_TEMPERATURE && int(humidity) == NP_HUMIDITY &&
        int(continentalness) == NP_CONTINENTALNESS && int(erosion) == NP_EROSION &&
        int(shift) == NP_SHIFT && int(weirdness) == NP_WEIRDNESS && int(noiseCount) == NP_MAX,
        "CUDA climate indices must match cubiomes");
    auto &seed = model.climate;
    const auto &ss = bn.ss;
    if (ss.len > 42 || ss.flen > 151 || !validDepth(bn.sp,5)) return false;
    model.root = int(bn.sp-ss.stack);
    for (int i=0; i<ss.flen; ++i) model.constants[i] = ss.fstack[i].val;
    for (int i=0; i<ss.len; ++i) {
        const Spline &sp = ss.stack[i];
        auto &packed = model.spline[i];
        packed.size = sp.len;
        packed.axis = sp.typ;
        for (int j=0; j<sp.len; ++j) {
            packed.knots[j] = sp.loc[j];
            packed.slopes[j] = sp.der[j];
            const Spline *child = sp.val[j];
            packed.child[j] = child->len == 1 ?
                ~int(reinterpret_cast<const FixSpline*>(child)-ss.fstack) : int(child-ss.stack);
        }
    }
    int end = 0;
    for (int i=0; i<NP_MAX; ++i) {
        const DoublePerlinNoise &dp = bn.climate[i];
        auto &n = seed.noise[i];
        n = {dp.amplitude,end,end+dp.octA.octcnt,end+dp.octA.octcnt+dp.octB.octcnt,0};
        if (n.end > int(sizeof(seed.octaves)/sizeof(Octave))) return false;
        double weight = 0;
        for (const OctaveNoise &stack : {dp.octA, dp.octB}) {
            for (int j=0; j<stack.octcnt; ++j) {
                const PerlinNoise &p = stack.octaves[j];
                Octave &o = seed.octaves[end++];
                if (o.y!=p.b || std::memcmp(o.perm,p.d,sizeof(o.perm))!=0) {
                    std::memcpy(o.perm,p.d,sizeof(o.perm));
                    o.yFraction = p.d2;
                    o.yFade = p.t2;
                    o.yFade32 = cuda_climate::fade(float(p.d2));
                    for (int k=0; k<257; ++k) {
                        int a = (p.d[k]+p.h2)&255;
                        o.yRows[k] = p.d[a] | (unsigned(p.d[a+1])<<8);
                    }
                }
                o.x = p.a; o.y = p.b; o.z = p.c;
                o.amplitude = p.amplitude; o.frequency = p.lacunarity;
                weight += std::abs(p.amplitude);
            }
        }
        // On a fixed lattice, corner gradients are bounded by 2. With
        // u=2^-24, each gradient rounds within 4u, the symmetric fade within
        // 16u, and each of the three convex blends adds at most 72u.
        // 2^-15 = 512u also covers the final cast and double accumulation.
        n.error = float((1.0+weight*std::abs(dp.amplitude))/32768.0);
    }
    return true;
}

const cuda_overworld::Model *packedModel(const BiomeNoise &noise)
{
    // Map and list workers can interleave different seeds. Recheck the actual
    // permutation bytes so an existing worker can reuse a prepared lattice.
    thread_local cuda_overworld::Model model{};
    return packModel(noise,model) ? &model : nullptr;
}

bool supportedTile(const Generator &g, Range r)
{
    int64_t cells = int64_t(r.sx)*r.sz;
    return viewerCudaEnabled() && g.dim == DIM_OVERWORLD && g.mc >= MC_1_18 &&
        (r.scale == 1 || (r.scale == 4 && g.bn.nptype < 0)) && r.sy == 1 &&
        r.sx > 0 && r.sz > 0 && cells >= 4096 && cells <= INT_MAX/2;
}

bool gpuBiomeTile(const Generator &g, Range r, int *ids, bool surface, int *heights,
                  ClimatePrecision precision, const Pos *center = nullptr)
{
    const auto *model = packedModel(g.bn);
    if (!model) return false;
    Range s = r.scale == 4 ? r : getVoronoiSrcRange(r);
    int count = r.sx*r.sz;
    cuda_overworld::Tile tile{{g.sha,r.x,r.y,r.z,r.sx,count,s.x,s.y,s.z,s.sx,s.sz},
        surface,heights != nullptr,int(precision),
        center ? cuda_overworld::Tile::Minima : cuda_overworld::Tile::Blocks,
        center ? center->x : 0,center ? center->z : 0,r.scale == 4};
    return runBatch("overworld biomes",count,&tile,model,sizeof(*model),ids,
                    (center ? 256 : count)*sizeof(int),g.mc,heights);
}

}

bool cudaOverworldBiomeTile(const Generator &g, Range r, int *ids, ClimatePrecision precision)
{
    if (!ids || !supportedTile(g,r)) return false;
    if (g.bn.nptype < 0) return gpuBiomeTile(g,r,ids,false,nullptr,precision);
    Range s = getVoronoiSrcRange(r);
    int count = r.sx*r.sz;
    int *src = ids+count;
    if (genBiomes(&g,src,s) != 0) return false;
    cuda_voronoi::Tile p{g.sha, r.x, r.y, r.z, r.sx, count,
        s.x, s.y, s.z, s.sx, s.sz};
    return viewerCudaRun("viewerOverworldVoronoi", count, &p, src,
        (size_t)s.sx * s.sz * s.sy * sizeof(*src), ids, count * sizeof(*ids));
}

bool cudaOverworldSurfaceTile(const Generator &g, Range r, int *ids, int *heights,
                              ClimatePrecision precision)
{
    if (!ids || r.scale != 1 || !supportedTile(g,r) || g.bn.nptype >= 0) return false;
    return gpuBiomeTile(g,r,ids,true,heights,precision);
}

bool cudaOverworldBiomeMinima(const Generator &g, Range r, Pos center, bool surface,
        ClimatePrecision precision, int minSide[256])
{
    if (!minSide || r.scale != 1 || !supportedTile(g,r) || g.bn.nptype >= 0) return false;
    return gpuBiomeTile(g,r,minSide,surface,nullptr,precision,&center);
}

bool cudaMayContainBiomes(const Generator &g, Range r,const unsigned required[4],bool &possible)
{
    if (!viewerCudaEnabled() || g.dim != DIM_OVERWORLD || g.mc < MC_1_18 || g.bn.nptype >= 0 ||
        r.scale != 1 || r.sy != 1 || r.sx<=0 || r.sz<=0 || int64_t(r.sx)*r.sz<4096)
        return false;
    const auto *model = packedModel(g.bn);
    if (!model) return false;
    Range s = getVoronoiSrcRange(r);
    unsigned seen[4]{};
    constexpr int tileSize = 1024;
    for (int z=0; z<s.sz; z+=tileSize) {
        for (int x=0; x<s.sx; x+=tileSize) {
            int w = std::min(tileSize,s.sx-x), h = std::min(tileSize,s.sz-z);
            cuda_overworld::Tile t{};
            t.grid.srcX = s.x+x; t.grid.srcZ = s.z+z;
            t.grid.srcWidth = w; t.grid.srcHeight = h;
            t.output = cuda_overworld::Tile::Potential;
            unsigned mask[4];
            if (!runBatch("spawn biome prefilter",w*h,&t,model,sizeof(*model),
                          mask,sizeof(mask),g.mc,nullptr)) return false;
            possible = true;
            for (int i=0; i<4; ++i) {
                seen[i] |= mask[i];
                possible &= (seen[i]&required[i]) == required[i];
            }
            if (possible) return true;
        }
    }
    return true;
}

bool cudaCheckBiomeFilter(const Generator &g, Range r, const BiomeFilter &f,
        const std::atomic_bool *stop, bool &matches)
{
    if ((f.flags & BF_APPROX) || !supportedTile(g,r) || g.bn.nptype >= 0) return false;
    uint64_t seen = 0, mutated = 0;
    bool hasExclusions = (f.biomeToExcl | f.biomeToExclM) != 0;
    bool hasPick = (f.biomeToPick | f.biomeToPickM) != 0;
    std::vector<int> ids;
    constexpr int tileSize = 256;
    // A saved search must never lose a seed to an approximate map boundary.
    ClimatePrecision precision = viewerMapPrecision();
    if (precision == ClimatePrecision::Mixed) precision = ClimatePrecision::Exact;
    matches = false;
    for (int dz=0; dz<r.sz; dz+=tileSize) {
        for (int dx=0; dx<r.sx; dx+=tileSize) {
            if (stop && *stop) { matches = false; return true; }
            Range t{r.scale,r.x+dx,r.z+dz,std::min(tileSize,r.sx-dx),std::min(tileSize,r.sz-dz),r.y,1};
            ids.resize(getMinCacheSize(&g,t.scale,t.sx,1,t.sz));
            if (t.sx*t.sz >= 4096) {
                if (!cudaOverworldBiomeTile(g,t,ids.data(),precision)) return false;
            } else if (genBiomes(&g,ids.data(),t)) {
                return false;
            }
            for (int i=0; i<t.sx*t.sz; ++i) {
                int id = ids[i];
                (id < 128 ? seen : mutated) |= UINT64_C(1) << (id & 63);
            }
            if ((seen & f.biomeToExcl) || (mutated & f.biomeToExclM)) {
                matches = false;
                return true;
            }
            matches = (seen & f.biomeToFind) == f.biomeToFind &&
                (mutated & f.biomeToFindM) == f.biomeToFindM &&
                (!hasPick || (seen & f.biomeToPick) || (mutated & f.biomeToPickM));
            if (matches && !hasExclusions) return true;
        }
    }
    return true;
}
