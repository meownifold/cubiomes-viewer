#ifndef CUDA_OVERWORLD_CUH
#define CUDA_OVERWORLD_CUH
#include "cuda_climate.cuh"
#include "cuda_voronoi.cuh"

// Check this real entry point when loading a module. Bump it when the layout
// of a by-value kernel parameter or a host-packed buffer changes.
#define VIEWER_CLIMATE_KERNEL viewerClimateColumnsV7
#define VIEWER_CUDA_STRING_IMPL(name) #name
#define VIEWER_CUDA_STRING(name) VIEWER_CUDA_STRING_IMPL(name)

namespace cuda_overworld {
struct SplineNode {
    int size, axis;
    float knots[12], slopes[12];
    int child[12]; // negative values index constants as ~child
};
struct Model {
    cuda_climate::Seed climate;
    SplineNode spline[42];
    float constants[151];
    int root;
};
struct alignas(8) Tree {
    int ranges[256][2], steps[8], order, count;
    struct Axis { int lo, hi, bins, offset; } axis[5];
    enum { maxSparse = 8 };
    int lutSize, sparseCount, sparse[maxSparse];
    enum { maxSignatures = 256 };
    unsigned possible[maxSignatures][4]; // temperature and continentalness bins
    // Storage following the header: original nodes, pairs of 16-bit leaf
    // indices, then byte maps from quantized climate values to axis bins.
};
struct Tile {
    cuda_voronoi::Tile grid;
    int surface, returnHeights, precision;
    enum Output { Blocks, Minima, Potential };
    Output output;
    int centerX, centerZ, quart;
};
struct Column {
    int climate[6], height, firstY;
    float offset;
    unsigned char ids[8];
};
enum { absent = 0x7fffffff };

struct PatchGrid { int x, z, width, count, shift; };
#ifdef __CUDACC__
__host__ __device__
#endif
static inline PatchGrid patchGrid(const Tile &tile)
{
    const auto &g = tile.grid;
    // Voronoi quart-cell boundaries have a +2 block origin. Surface height
    // changes at a +0 origin, so split the surface into their 2×2 intersections.
    int shift = tile.surface ? 1 : 2;
    int origin = tile.surface ? 0 : 2;
    int x = (g.x-origin)>>shift, z = (g.z-origin)>>shift;
    int w = ((g.x+g.width-1-origin)>>shift)-x+1;
    int h = ((g.z+g.count/g.width-1-origin)>>shift)-z+1;
    return {x*(1<<shift)+origin,z*(1<<shift)+origin,w,w*h,shift};
}

#ifdef __CUDACC__
// Spline depth is checked while packing the model. Unrolling avoids device
// recursion and preserves the float intermediates and double lerps in getSpline.
template<int levels>
static __device__ float splineAt(const Model &m, int index, const float *v)
{
    if (index < 0) return m.constants[~index];
    const SplineNode &s = m.spline[index];
    float f = v[s.axis];
    int i = 0;
    while (i < s.size && s.knots[i] < f) ++i;
    if (i == 0 || i == s.size) {
        if (i) --i;
        return splineAt<levels-1>(m,s.child[i],v) + s.slopes[i]*(f-s.knots[i]);
    }
    float span = s.knots[i]-s.knots[i-1], t = (f-s.knots[i-1])/span;
    float a = splineAt<levels-1>(m,s.child[i-1],v);
    float b = splineAt<levels-1>(m,s.child[i],v);
    float p = s.slopes[i-1]*span-(b-a), q = -s.slopes[i]*span+(b-a);
    return cuda_climate::blend(double(t),double(a),double(b)) +
        (t*(1.0F-t))*cuda_climate::blend(double(t),double(p),double(q));
}
template<> __device__ inline float splineAt<0>(const Model &m,int index,const float *)
{
    return m.constants[~index];
}

static __device__ float scaledDepth(float offset, int y)
{
    float d = 1.0-y/32.0-83.0/160.0+offset;
    return 10000.0F*d;
}

static __device__ Column makeColumn(const Model *model,const cuda_climate::Sample &s)
{
    float peaks = -(fabsf(fabsf(s.w)-0.6666667F)-0.33333334F)*3.0F;
    float v[] = {s.c,s.e,peaks,s.w};
    float off = splineAt<5>(*model,model->root,v)+0.015F;
    return {{(int)(10000.F*s.t),(int)(10000.F*s.h),(int)(10000.F*s.c),
        (int)(10000.F*s.e),0,(int)(10000.F*s.w)},
        (int)floorf((float)(int(scaledDepth(off,0))/76.0)),0,off,{}};
}

template<typename T>
static __device__ Column climateColumn(const Model *model,int x,int z)
{
    return makeColumn(model,cuda_climate::climateAt<T>(&model->climate,x,z));
}

static __device__ Column mixedColumn(const Model *model,int x,int z,bool surface)
{
    Column c = climateColumn<float>(model,x,z);
    if (surface) {
        // Y~ changes on a multiple of 76 in quantized depth. Near a rounding
        // boundary, recompute the source column before its Y selects a biome.
        float d = scaledDepth(c.offset,0);
        const float band = 0.125f; // one eighth of a climate-table quantum
        if (floorf(float(int(d-band))/76.0f) != floorf(float(int(d+band))/76.0f))
            c = climateColumn<double>(model,x,z);
    }
    return c;
}

extern "C" __global__ void VIEWER_CLIMATE_KERNEL(Tile tile, const Model *model, Column *columns)
{
    const auto &g = tile.grid;
    int i = blockIdx.x*blockDim.x+threadIdx.x;
    if (i < g.srcWidth*g.srcHeight)
        columns[i] = climateColumn<double>(model,g.srcX+i%g.srcWidth,g.srcZ+i/g.srcWidth);
}

extern "C" __global__ void viewerClimateColumnsMixed(Tile tile, const Model *model, Column *columns)
{
    const auto &g = tile.grid;
    int i = blockIdx.x*blockDim.x+threadIdx.x;
    if (i < g.srcWidth*g.srcHeight)
        columns[i] = mixedColumn(model,g.srcX+i%g.srcWidth,g.srcZ+i/g.srcWidth,tile.surface);
}

static __device__ unsigned long long boxDistance(const Tree &t,unsigned long long node,const int *point)
{
    unsigned long long sum = 0;
    #pragma unroll
    for (int axis=0; axis<6; ++axis) {
        const int *range = t.ranges[(node>>(axis*8)) & 255];
        long long d = max(0,max(point[axis]-range[1],range[0]-point[axis]));
        sum += d*d;
    }
    return sum;
}

static __device__ int treeSearch(const Tree &t,const int *point)
{
    const auto *nodes = reinterpret_cast<const unsigned long long*>(&t+1);
    // Same depth-first sibling order and strict improvement as climateToBiome.
    // The final incomplete branch may skip levels in the encoded tree.
    struct Frame { int next, stop, stride, depth; };
    Frame stack[8];
    int used = 0, idx = 0, level = 0, bestId = 0;
    unsigned long long best = ~0ULL;
    for (;;) {
        unsigned long long node = nodes[idx];
        unsigned long long dist = boxDistance(t,node,point);
        if (dist < best) {
            if ((node>>56) == 255) {
                best = dist;
                bestId = (node>>48)&255;
                if (!dist) break;
            } else {
                int stride;
                do { stride = t.steps[level++]; } while (idx+stride >= t.count);
                int child = node>>48;
                stack[used++] = {child,min(t.count,child+t.order*stride),stride,level};
            }
        }
        while (used && stack[used-1].next >= stack[used-1].stop) --used;
        if (!used) break;
        Frame &frame = stack[used-1];
        idx = frame.next;
        frame.next += frame.stride;
        level = frame.depth;
    }
    return bestId;
}

static __device__ int climateToId(const Tree &t,const int *point)
{
    if (!t.lutSize) return treeSearch(t,point);

    const auto *nodes = reinterpret_cast<const unsigned long long*>(&t+1);
    const auto *pairs = reinterpret_cast<const unsigned*>(nodes+t.count);
    const auto *bins = reinterpret_cast<const unsigned char*>(pairs+t.lutSize);
    int key = 0;
    unsigned long long horizontal = 0;
    #pragma unroll
    for (int a=0; a<5; ++a) {
        int value = point[a == 4 ? 5 : a];
        const Tree::Axis &axis = t.axis[a];
        int clamped = min(max(value,axis.lo),axis.hi);
        long long d = value-clamped;
        horizontal += d*d;
        key = key*axis.bins+bins[axis.offset+clamped-axis.lo];
    }
    unsigned pair = pairs[key];
    int low = pair & 0xffff, high = pair >> 16;
    if (low == 0xffff || high == 0xffff) return treeSearch(t,point);
    // Both rectangles contain the clamped horizontal point, so their distance
    // equals the distance to the envelope. No rectangle can be nearer in
    // these five dimensions. Compare the two depth planes and every exception.
    int v = point[4];
    int leaf = v < 5000 ? low : v > 5000 ? high : min(low,high);
    long long dv = v <= 5000 ? v : v-10000;
    unsigned long long best = horizontal+dv*dv;
    for (int i=0; i<t.sparseCount; ++i) {
        int idx = t.sparse[i];
        unsigned long long distance = boxDistance(t,nodes[idx],point);
        if (distance < best || (distance == best && idx < leaf)) {
            best = distance;
            leaf = idx;
        }
    }
    return (nodes[leaf]>>48)&255;
}

// A Voronoi selection can only choose one of the horizontal quart cells in
// this source range. For each cell, include EVERY biome possible at its exact
// temperature and continentalness across all other coordinates and depths.
extern "C" __global__ void viewerPossibleBiomes(Tile tile,const Model *model,const Tree *tree,unsigned *out)
{
    __shared__ unsigned seen[4];
    int lane = threadIdx.x;
    if (!tree->lutSize || tree->axis[0].bins*tree->axis[2].bins > Tree::maxSignatures) {
        if (blockIdx.x==0 && lane<4) out[lane]=~0u;
        return;
    }
    if (lane<4) seen[lane]=0;
    __syncthreads();
    const auto &g=tile.grid;
    int i=blockIdx.x*blockDim.x+lane;
    if (i<g.srcWidth*g.srcHeight) {
        double x=g.srcX+i%g.srcWidth,z=g.srcZ+i/g.srcWidth;
        double px,pz;
        cuda_climate::shifted<double>(model->climate,x,z,px,pz);
        int t=int(10000.f*float(cuda_climate::sample<double,true>(model->climate,cuda_climate::temperature,px,0,pz)));
        int c=int(10000.f*float(cuda_climate::sample<double,true>(model->climate,cuda_climate::continentalness,px,0,pz)));
        const auto *nodes=reinterpret_cast<const unsigned long long*>(tree+1);
        const auto *pairs=reinterpret_cast<const unsigned*>(nodes+tree->count);
        const auto *bins=reinterpret_cast<const unsigned char*>(pairs+tree->lutSize);
        const auto &ta=tree->axis[0], &ca=tree->axis[2];
        int ti=bins[ta.offset+min(max(t,ta.lo),ta.hi)-ta.lo];
        int ci=bins[ca.offset+min(max(c,ca.lo),ca.hi)-ca.lo];
        const auto *mask=tree->possible[ti*ca.bins+ci];
        #pragma unroll
        for (int k=0;k<4;++k) atomicOr(seen+k,mask[k]);
    }
    __syncthreads();
    if (lane<4) atomicOr(out+lane,seen[lane]);
}

static __device__ int biomeAt(const Tree &t,const Column &column,int y)
{
    int point[6];
    #pragma unroll
    for (int i=0; i<6; ++i) point[i] = column.climate[i];
    point[4] = int(scaledDepth(column.offset,y));
    return climateToId(t,point);
}

extern "C" __global__ void viewerQuartBiomes(Tile tile,const Tree *tree,const Column *columns,int *out)
{
    int i = blockIdx.x*blockDim.x+threadIdx.x;
    if (i < tile.grid.count) out[i] = biomeAt(*tree,columns[i],tile.grid.y);
}

static __device__ void sourceYRange(const Tile &tile,const Column *columns,int i,int &first,int &last)
{
    const auto &g = tile.grid;
    int lo = g.y, hi = g.y;
    if (tile.surface) {
        // A source cell can be selected only by blocks in its own or an
        // adjacent quart column. Usually this needs just two or three Y levels.
        int x = i%g.srcWidth, z = i/g.srcWidth;
        lo = hi = columns[i].height;
        for (int j=max(0,z-1); j<=min(z+1,g.srcHeight-1); ++j)
            for (int k=max(0,x-1); k<=min(x+1,g.srcWidth-1); ++k) {
                int h = columns[j*g.srcWidth+k].height;
                lo = min(lo,h); hi = max(hi,h);
            }
    }
    first = (lo-2)>>2;
    last = ((hi-2)>>2)+1;
}

extern "C" __global__ void viewerClassifyColumns(Tile tile,const Tree *tree,Column *columns)
{
    int i = blockIdx.x*blockDim.x+threadIdx.x;
    if (i >= tile.grid.srcWidth*tile.grid.srcHeight) return;
    int first,last;
    sourceYRange(tile,columns,i,first,last);
    Column &c = columns[i];
    c.firstY = first;
    for (int y=first; y<=last && y<first+8; ++y)
        c.ids[y-first] = biomeAt(*tree,c,y);
}

static __device__ int centeredSide(const Tile &tile,int x,int z)
{
    int dx = x-tile.centerX, dz = z-tile.centerZ;
    return max(-2*min(dx,dz),2*max(dx,dz)+1);
}

// All blocks in a patch use the same eight Voronoi candidates and height.
// In a uniform patch the selected corner cannot affect the biome. At a
// boundary, generate each corner's jitter once and reuse it across the patch.
template<bool minima>
static __device__ void resolvePatch(const Tile &tile,const Tree &tree,const Column *columns,
                                    const PatchGrid &p,int index,int *out)
{
    if (index >= p.count) return;
    const auto &g = tile.grid;
    int size = 1<<p.shift;
    int x0 = p.x+(index%p.width)*size, z0 = p.z+(index/p.width)*size;
    int x1 = min(x0+size,g.x+g.width), z1 = min(z0+size,g.z+g.count/g.width);
    x0 = max(x0,g.x);
    z0 = max(z0,g.z);
    int height = tile.surface ? columns[((z0>>2)-g.srcZ)*g.srcWidth+(x0>>2)-g.srcX].height : g.y;
    int cx = (x0-2)>>2, cy = (height-2)>>2, cz = (z0-2)>>2;
    int ids[8];
    bool uniform = true;
    #pragma unroll
    for (int corner=0; corner<8; ++corner) {
        const Column &c = columns[(cz-g.srcZ+(corner&1))*g.srcWidth+cx-g.srcX+(corner>>2)];
        int y = cy+((corner>>1)&1);
        unsigned offset = unsigned(y-c.firstY);
        ids[corner] = offset<8 ? c.ids[offset] : biomeAt(tree,c,y);
        if (corner && ids[corner]!=ids[0]) uniform = false;
    }
    if (minima && uniform) {
        // The coordinate-wise closest block minimizes the centered width,
        // including the one-block asymmetry on even sizes.
        int x = min(max(tile.centerX,x0),x1-1), z = min(max(tile.centerZ,z0),z1-1);
        atomicMin(out+ids[0],centeredSide(tile,x,z));
        return;
    }
    int jx[8], jy[8], jz[8];
    if (!uniform) {
        #pragma unroll
        for (int k=0; k<8; ++k) {
            int bx=k>>2, by=(k>>1)&1, bz=k&1;
            auto j = cuda_voronoi::cornerJitter(g.sha,cx+bx,cy+by,cz+bz);
            jx[k] = j.x-bx*40960;
            jy[k] = j.y+((height-2)&3)*10240-by*40960;
            jz[k] = j.z-bz*40960;
        }
    }
    for (int z=z0; z<z1; ++z) {
        for (int x=x0; x<x1; ++x) {
            int id=ids[0];
            if (!uniform) {
                unsigned long long nearest=~0ULL;
                #pragma unroll
                for (int k=0; k<8; ++k) {
                    long long dx=jx[k]+((x-2)&3)*10240, dy=jy[k], dz=jz[k]+((z-2)&3)*10240;
                    unsigned long long dist=dx*dx+dy*dy+dz*dz;
                    if (dist<nearest) { nearest=dist; id=ids[k]; }
                }
            }
            if (minima) {
                atomicMin(out+id,centeredSide(tile,x,z));
            } else {
                int i=(z-g.z)*g.width+x-g.x;
                out[i]=id;
                if (tile.returnHeights) out[g.count+i]=height;
            }
        }
    }
}

extern "C" __global__ void viewerResolveBiomes(Tile tile,const Tree *tree,const Column *columns,int *output)
{
    resolvePatch<false>(tile,*tree,columns,patchGrid(tile),blockIdx.x*blockDim.x+threadIdx.x,output);
}

extern "C" __global__ void viewerNearestBiomes(Tile tile,const Tree *tree,const Column *columns,int *minSide)
{
    __shared__ int local[256];
    for (int id=threadIdx.x; id<256; id+=blockDim.x) local[id] = absent;
    __syncthreads();
    resolvePatch<true>(tile,*tree,columns,patchGrid(tile),blockIdx.x*blockDim.x+threadIdx.x,local);
    __syncthreads();
    for (int id=threadIdx.x; id<256; id+=blockDim.x)
        if (local[id] != absent) atomicMin(minSide+id,local[id]);
}
#endif
}
#endif
