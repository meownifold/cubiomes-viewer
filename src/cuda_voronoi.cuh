#ifndef CUDA_VORONOI_CUH
#define CUDA_VORONOI_CUH

namespace cuda_voronoi {
struct Tile {
    unsigned long long sha;
    int x, y, z, width, count;
    int srcX, srcY, srcZ, srcWidth, srcHeight; // srcHeight is the Z extent
};
#ifdef __CUDACC__
#define VORONOI_FN static __device__ __forceinline__
#else
#define VORONOI_FN static inline
#endif

VORONOI_FN unsigned long long step(unsigned long long state, unsigned long long salt)
{
    return state * (state * 6364136223846793005ULL + 1442695040888963407ULL) + salt;
}

VORONOI_FN int jitter(unsigned long long state)
{
    return ((int)((state >> 24) & 1023) - 512) * 36;
}

struct Jitter { int x, y, z; };
VORONOI_FN Jitter cornerJitter(unsigned long long sha,int cx,int cy,int cz)
{
    unsigned long long s = step(step(step(sha,cx),cy),cz);
    s = step(step(step(s,cx),cy),cz);
    int x = jitter(s);
    s = step(s,sha);
    return {x,jitter(s),jitter(step(s,sha))};
}

// Integer Voronoi distance and tie order from cubiomes' voronoiAccess3D.
VORONOI_FN int sourceIndex(const Tile &p, int i)
{
    int x = p.x + i % p.width - 2, y = p.y - 2, z = p.z + i / p.width - 2;
    unsigned long long nearest = ~0ULL;
    int index = 0;
    for (int corner = 0; corner < 8; corner++)
    {
        int bx = corner >> 2, by = (corner >> 1) & 1, bz = corner & 1;
        int cx = (x >> 2) + bx, cy = (y >> 2) + by, cz = (z >> 2) + bz;
        Jitter j = cornerJitter(p.sha,cx,cy,cz);
        long long dx = j.x + (x & 3) * 10240 - bx * 40960;
        long long dy = j.y + (y & 3) * 10240 - by * 40960;
        long long dz = j.z + (z & 3) * 10240 - bz * 40960;
        unsigned long long distance = dx*dx + dy*dy + dz*dz;
        if (distance < nearest)
        {
            nearest = distance;
            index = ((cy - p.srcY) * p.srcHeight + cz - p.srcZ) * p.srcWidth + cx - p.srcX;
        }
    }
    return index;
}
#undef VORONOI_FN
}

#ifdef __CUDACC__
extern "C" __global__ void viewerOverworldVoronoi(cuda_voronoi::Tile p, const int *src, int *out)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < p.count) out[i] = src[cuda_voronoi::sourceIndex(p, i)];
}
extern "C" __global__ void viewerSurfaceIndices(cuda_voronoi::Tile p, const int *heights, int *out)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < p.count) {
        p.y = heights[i];
        out[i] = cuda_voronoi::sourceIndex(p,i);
    }
}
#endif
#endif
