// Chunk-scale End biomes, based on mapEndBiome and sampleSimplex2D in cubiomes.
// This header is compiled by NVRTC and by the CPU comparison test.
#ifndef VIEWER_CUDA_BIOMES_CUH
#define VIEWER_CUDA_BIOMES_CUH

#if defined(__CUDACC__) || defined(__CUDACC_RTC__)
#define END_INLINE static __device__ __forceinline__
#else
#define END_INLINE static inline
#endif

namespace viewer_end
{
enum { tileWidth = 16, tileHeight = 8, blockSize = tileWidth * tileHeight };
// For an island at (ax, az) the distance is measured from (2*x+1, 2*z+1).
// The smallest squared weight is 81. Outside [x-6, x+7] the squared
// weighted distance exceeds 14400, the largest cubiomes biome threshold.
enum { haloWidth = tileWidth + 13, haloHeight = tileHeight + 13 };
enum { central = 9, smallIslands = 40, midlands = 41, highlands = 42, barrens = 43 };

struct Tile {
    int x, z, width, height, outerRings;
};

struct Island {
    int x, z, weight;
};

END_INLINE int floorInt(double value)
{
    int i = (int)value;
    return i - (value < i);
}

END_INLINE double simplexCorner(int hash, double x, double z)
{
    double t = 0.5 - x*x - z*z;
    if (t < 0)
        return 0;
    double gradient;
    switch (hash % 12) {
    case 0: gradient = x+z; break;
    case 1: gradient = -x+z; break;
    case 2: gradient = x-z; break;
    case 3: gradient = -x-z; break;
    case 4: case 6: gradient = x; break;
    case 5: case 7: gradient = -x; break;
    case 8: case 10: gradient = z; break;
    default: gradient = -z; break;
    }
    t *= t;
    return t*t*gradient;
}

END_INLINE double simplex(const unsigned char *perm, int x, int z)
{
    // Rounded doubles for (sqrt(3)-1)/2 and (3-sqrt(3))/6 in noise.c.
    const double skew = 0.36602540378443860;
    const double unskew = 0.21132486540518713;
    double shift = (x+z) * skew;
    int ix = floorInt(x + shift);
    int iz = floorInt(z + shift);
    double unshift = (ix+iz) * unskew;
    double x0 = x - (ix-unshift);
    double z0 = z - (iz-unshift);
    int dx = x0 > z0, dz = 1-dx;
    int g0 = perm[(perm[iz & 255] + ix) & 255];
    int g1 = perm[(perm[(iz+dz) & 255] + ix+dx) & 255];
    int g2 = perm[(perm[(iz+1) & 255] + ix+1) & 255];
    double sum = simplexCorner(g0, x0, z0);
    sum += simplexCorner(g1, x0-dx+unskew, z0-dz+unskew);
    sum += simplexCorner(g2, x0-1.0+2.0*unskew, z0-1.0+2.0*unskew);
    return 70.0 * sum;
}

END_INLINE int islandWeight(const unsigned char *perm, int x, int z)
{
    if ((long long)x*x + (long long)z*z <= 4096 || simplex(perm, x, z) >= -0.9f)
        return 0;
    float ax = (float)(x < 0 ? -x : x);
    float az = (float)(z < 0 ? -z : z);
    unsigned int v = (unsigned int)(ax*3439.0f + az*147.0f) % 13 + 9;
    return v*v;
}

END_INLINE unsigned char biome(int x, int z, int outerRings, const Island *islands, int count)
{
    if ((long long)x*x + (long long)z*z <= 4096)
        return central;
    int hx = 2*x+1, hz = 2*z+1;
    if (outerRings && (((long long)hx*hx + (long long)hz*hz) & 0x80000000LL))
        return barrens;
    int best = 14401;
    for (int i = 0; i < count; ++i) {
        int dx = hx - 2*islands[i].x, dz = hz - 2*islands[i].z;
        int distance = (dx*dx + dz*dz) * islands[i].weight;
        if (distance < 3600)
            return highlands;
        if (distance < best)
            best = distance;
    }
    return best <= 10000 ? midlands : (best <= 14400 ? barrens : smallIslands);
}
}

#if defined(__CUDACC__) || defined(__CUDACC_RTC__)
extern "C" __global__ void viewerEndBiomes(viewer_end::Tile tile,
        const unsigned char *perm, unsigned char *out)
{
    using namespace viewer_end;
    __shared__ Island islands[haloWidth * haloHeight];
    __shared__ int count;
    int lane = threadIdx.x;
    int columns = (tile.width + tileWidth-1) / tileWidth;
    int bx = (blockIdx.x % columns) * tileWidth;
    int bz = (blockIdx.x / columns) * tileHeight;

    if (lane == 0)
        count = 0;
    __syncthreads();
    for (int i = lane; i < haloWidth * haloHeight; i += blockSize) {
        int ax = tile.x + bx + i % haloWidth - 6;
        int az = tile.z + bz + i / haloWidth - 6;
        int weight = islandWeight(perm, ax, az);
        if (weight) {
            int slot = atomicAdd(&count, 1);
            islands[slot] = {ax, az, weight};
        }
    }
    __syncthreads();
    int col = bx + lane % tileWidth, row = bz + lane / tileWidth;
    if (col < tile.width && row < tile.height)
        out[row*tile.width+col] = biome(tile.x+col, tile.z+row, tile.outerRings, islands, count);
}
#endif
#undef END_INLINE
#endif
