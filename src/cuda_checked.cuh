#ifndef CUDA_CHECKED_CUH
#define CUDA_CHECKED_CUH
#include "cuda_overworld.cuh"

namespace cuda_checked {
using namespace cuda_overworld;
struct Interval { float lo, hi; };
struct Envelope {
    int lo[6], hi[6];
    Interval offset;
    int exact;
};

#ifdef __CUDACC__
// Directed rounding encloses both the float intermediates and the double
// lerps in cubiomes. The input intervals enclose the exact climate samples.
static __device__ Interval point(float x) { return {x,x}; }
static __device__ Interval add(Interval a,Interval b)
{
    return {__fadd_rd(a.lo,b.lo),__fadd_ru(a.hi,b.hi)};
}
static __device__ Interval sub(Interval a,Interval b)
{
    return {__fsub_rd(a.lo,b.hi),__fsub_ru(a.hi,b.lo)};
}
static __device__ Interval mul(Interval a,Interval b)
{
    return {fminf(fminf(__fmul_rd(a.lo,b.lo),__fmul_rd(a.lo,b.hi)),
                  fminf(__fmul_rd(a.hi,b.lo),__fmul_rd(a.hi,b.hi))),
            fmaxf(fmaxf(__fmul_ru(a.lo,b.lo),__fmul_ru(a.lo,b.hi)),
                  fmaxf(__fmul_ru(a.hi,b.lo),__fmul_ru(a.hi,b.hi)))};
}
static __device__ Interval blend(Interval t,Interval a,Interval b)
{
    return add(a,mul(t,sub(b,a)));
}
static __device__ Interval absolute(Interval a)
{
    if (a.lo>=0) return a;
    if (a.hi<=0) return {-a.hi,-a.lo};
    return {0,fmaxf(-a.lo,a.hi)};
}

template<int levels>
static __device__ __noinline__ Interval splineRange(const Model &m,int index,const Interval *v,bool &ok)
{
    if (index<0) return point(m.constants[~index]);
    const SplineNode &s=m.spline[index];
    Interval f=v[s.axis];
    int i=0;
    while (i<s.size && s.knots[i]<f.lo) ++i;
    if (i<s.size && s.knots[i]<f.hi) { ok=false; return point(0); }
    if (i==0 || i==s.size) {
        if (i) --i;
        return add(splineRange<levels-1>(m,s.child[i],v,ok),mul(point(s.slopes[i]),sub(f,point(s.knots[i]))));
    }
    float span=s.knots[i]-s.knots[i-1];
    Interval dx=sub(f,point(s.knots[i-1]));
    Interval t={__fdiv_rd(dx.lo,span),__fdiv_ru(dx.hi,span)};
    Interval a=splineRange<levels-1>(m,s.child[i-1],v,ok), b=splineRange<levels-1>(m,s.child[i],v,ok);
    Interval diff=sub(b,a);
    Interval p=sub(point(s.slopes[i-1]*span),diff), q=add(point(-s.slopes[i]*span),diff);
    return add(blend(t,a,b),mul(mul(t,sub(point(1),t)),blend(t,p,q)));
}
template<> __device__ inline Interval splineRange<0>(const Model &m,int index,const Interval *,bool &)
{
    return point(m.constants[~index]);
}

static __device__ Interval noiseRange(float sample,float error)
{
    return {__fsub_rd(sample,error),__fadd_ru(sample,error)};
}
static __device__ int rawHeight(float off)
{
    return int(floorf(float(int(scaledDepth(off,0))/76.0)));
}

static __device__ Envelope columnEnvelope(const Model *model,const cuda_climate::Sample &s,bool surface)
{
    const auto *noise=model->climate.noise;
    float sample[6]={s.t,s.h,s.c,s.e,0,s.w};
    Interval bounds[6];
    Envelope envelope{};
    for (int a=0; a<6; ++a) {
        bounds[a]=noiseRange(sample[a],noise[a].error);
        envelope.lo[a]=int(10000.f*bounds[a].lo);
        envelope.hi[a]=int(10000.f*bounds[a].hi);
    }
    Interval peaks=mul(sub(absolute(sub(absolute(bounds[5]),point(0.6666667f))),point(0.33333334f)),point(-3));
    Interval axes[]={bounds[2],bounds[3],peaks,bounds[5]};
    bool certified=true;
    envelope.offset=add(splineRange<5>(*model,model->root,axes,certified),point(0.015f));
    envelope.exact=!certified || (surface && rawHeight(envelope.offset.lo)!=rawHeight(envelope.offset.hi));
    return envelope;
}

extern "C" __global__ void viewerCheckedColumns(Tile tile,const Model *model,Column *columns,
                                                Envelope *ranges,unsigned *recomputed)
{
    const auto &g=tile.grid;
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i>=g.srcWidth*g.srcHeight) return;
    double px,pz;
    cuda_climate::shifted<double>(model->climate,g.srcX+i%g.srcWidth,g.srcZ+i/g.srcWidth,px,pz);
    auto s=cuda_climate::fields<float>(&model->climate,px,pz);
    Envelope envelope=columnEnvelope(model,s,tile.surface);
    if (envelope.exact) {
        s=cuda_climate::fields<double>(&model->climate,px,pz);
        if (recomputed) atomicAdd(recomputed,1u);
    }
    columns[i]=makeColumn(model,s);
    ranges[i]=envelope;
}

static __device__ long long distanceTo(int x,const int *r)
{
    return max(0,max(r[0]-x,x-r[1]));
}

static __device__ unsigned long long planeDistance(int depth)
{
    long long d = depth<=5000 ? depth : depth-10000;
    return d*d;
}

// Most columns stay in one surface biome over their entire source Y range.
// Bound the nearest of the two dense depth planes and discard a cave leaf as
// soon as its lower distance exceeds that bound. Ambiguous columns still use
// the per-Y certificate below, including its exact tie order.
static __device__ bool stableDenseRange(const Tree &t,const unsigned long long *nodes,unsigned pair,
        const Envelope &e,int first,int last,unsigned long long horizontalUpper)
{
    int lo = int(scaledDepth(e.offset.lo,last)), hi = int(scaledDepth(e.offset.hi,first));
    int low = pair&0xffff, high = pair>>16;
    unsigned id = (nodes[hi<5000 ? low : high]>>48)&255;
    if (lo<=5000 && hi>=5000 && ((nodes[low]>>48)&255)!=((nodes[high]>>48)&255))
        return false;
    unsigned long long depthUpper = max(planeDistance(lo),planeDistance(hi));
    if (lo<=5000 && hi>=5000) depthUpper = max(depthUpper,25000000ULL);
    unsigned long long upper = horizontalUpper+depthUpper;
    for (int j=0; j<t.sparseCount; ++j) {
        unsigned long long node = nodes[t.sparse[j]];
        if (((node>>48)&255)==id) continue;
        const int *r = t.ranges[(node>>32)&255];
        long long d = max(0,max(r[0]-hi,lo-r[1]));
        unsigned long long lower = d*d;
        if (lower>upper) continue;
        #pragma unroll
        for (int i=0; i<5; ++i) {
            int a = i==4 ? 5 : i;
            r = t.ranges[(node>>(8*a))&255];
            d = max(0,max(r[0]-e.hi[a],e.lo[a]-r[1]));
            lower += d*d;
        }
        if (lower<=upper) return false;
    }
    return true;
}
static __device__ bool stableWinner(const Tree &t,const unsigned long long *nodes,unsigned pair,
                                     const Envelope &e,int y)
{
    int zlo=int(scaledDepth(e.offset.lo,y)),zhi=int(scaledDepth(e.offset.hi,y));
    unsigned long long lower[Tree::maxSparse+2], bestUpper=~0ULL;
    int leaf[Tree::maxSparse+2],best=-1;
    int count=t.sparseCount+2;
    for (int j=0; j<count; ++j) {
        int index=j<2 ? (j==0 ? int(pair&0xffff) : int(pair>>16)) : t.sparse[j-2];
        leaf[j]=index;
        unsigned long long node=nodes[index], l=0, u=0;
        #pragma unroll
        for (int a=0; a<6; ++a) {
            int lo=a==4 ? zlo : e.lo[a], hi=a==4 ? zhi : e.hi[a];
            const int *r=t.ranges[(node>>(a*8))&255];
            long long dn=max(0,max(r[0]-hi,lo-r[1]));
            long long df=max(distanceTo(lo,r),distanceTo(hi,r));
            l+=dn*dn; u+=df*df;
        }
        lower[j]=l;
        if (u<bestUpper || (u==bestUpper && index<best)) { bestUpper=u; best=index; }
    }
    unsigned biome=(nodes[best]>>48)&255;
    for (int j=0; j<count; ++j) {
        if (((nodes[leaf[j]]>>48)&255)==biome) continue;
        if (lower[j]<bestUpper || (lower[j]==bestUpper && leaf[j]<best)) return false;
    }
    return true;
}

static __device__ bool stableColumn(const Tile &tile,const Tree &t,const Column *columns,int i,const Envelope &e)
{
    if (!t.lutSize) return false;
    const auto *nodes=reinterpret_cast<const unsigned long long*>(&t+1);
    const auto *pairs=reinterpret_cast<const unsigned*>(nodes+t.count);
    const auto *bins=reinterpret_cast<const unsigned char*>(pairs+t.lutSize);
    int key=0;
    unsigned long long horizontalUpper=0;
    for (int a=0; a<5; ++a) {
        const Tree::Axis &axis=t.axis[a];
        int n=a==4 ? 5 : a;
        int lo=bins[axis.offset+min(max(e.lo[n],axis.lo),axis.hi)-axis.lo];
        int hi=bins[axis.offset+min(max(e.hi[n],axis.lo),axis.hi)-axis.lo];
        if (lo!=hi) return false;
        key=key*axis.bins+lo;
        long long d=max(0,max(axis.lo-e.lo[n],e.hi[n]-axis.hi));
        horizontalUpper+=d*d;
    }
    unsigned pair=pairs[key];
    if ((pair&0xffff)==0xffff || (pair>>16)==0xffff) return false;
    int first=tile.grid.y, last=first;
    if (!tile.quart) sourceYRange(tile,columns,i,first,last);
    if (stableDenseRange(t,nodes,pair,e,first,last,horizontalUpper)) return true;
    // Long cliffs use an uncached classification for some blocks.
    if (last-first>=8) return false;
    for (int y=first; y<=last; ++y)
        if (!stableWinner(t,nodes,pair,e,y)) return false;
    return true;
}

extern "C" __global__ void viewerCheckBoundaries(Tile tile,const Model *model,const Tree *tree,Column *columns,
                                                  const Envelope *ranges,unsigned *recomputed)
{
    const auto &g=tile.grid;
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i>=g.srcWidth*g.srcHeight || ranges[i].exact) return;
    if (stableColumn(tile,*tree,columns,i,ranges[i])) return;
    Column c=climateColumn<double>(model,g.srcX+i%g.srcWidth,g.srcZ+i/g.srcWidth);
    // Neighboring threads read height to determine their Voronoi source range.
    // This column's height was already certified in the previous kernel.
    for (int a=0; a<6; ++a) columns[i].climate[a]=c.climate[a];
    columns[i].offset=c.offset;
    if (recomputed) atomicAdd(recomputed,1u);
}

// queue[0..1] are the batch sizes. Each column occurs at most once in the
// following index array. Kernel boundaries publish both counts and entries.
extern "C" __global__ void viewerQueueColumns(Tile tile,const Model *model,const Tree *tree,
                                              Column *columns,Envelope *ranges,unsigned *queue)
{
    const auto &g=tile.grid;
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i>=g.srcWidth*g.srcHeight) return;
    double px,pz;
    cuda_climate::shifted<double>(model->climate,g.srcX+i%g.srcWidth,g.srcZ+i/g.srcWidth,px,pz);
    auto s=cuda_climate::fields<float>(&model->climate,px,pz);
    Envelope e=columnEnvelope(model,s,tile.surface);
    if (tile.surface) ranges[i]=e;
    // Fixed Y needs no neighboring heights, so both checks can feed batch 0.
    if (e.exact || (!tile.surface && !stableColumn(tile,*tree,columns,i,e))) {
        queue[2+atomicAdd(queue,1u)]=i;
        return;
    }
    columns[i]=makeColumn(model,s);
}

extern "C" __global__ void viewerQueueBoundaries(Tile tile,const Tree *tree,const Column *columns,
                                                 const Envelope *ranges,unsigned *queue)
{
    int i=blockIdx.x*blockDim.x+threadIdx.x;
    if (i>=tile.grid.srcWidth*tile.grid.srcHeight || ranges[i].exact) return;
    if (!stableColumn(tile,*tree,columns,i,ranges[i]))
        queue[2+queue[0]+atomicAdd(queue+1,1u)]=i;
}

extern "C" __global__ void viewerRefineQueue(Tile tile,const Model *model,Column *columns,
                                             const unsigned *queue,int batch)
{
    unsigned start=batch ? queue[0] : 0;
    const auto &g=tile.grid;
    for (unsigned k=blockIdx.x*blockDim.x+threadIdx.x; k<queue[batch]; k+=blockDim.x*gridDim.x) {
        int i=queue[2+start+k];
        columns[i]=climateColumn<double>(model,g.srcX+i%g.srcWidth,g.srcZ+i/g.srcWidth);
    }
}
#endif
}
#endif
