#ifndef CUDA_STRUCTURES_CUH
#define CUDA_STRUCTURES_CUH

// Keep the by-value kernel arguments identical on the host and in PTX.
namespace cuda_structures {
enum Placement { Uniform, Triangular, BuriedTreasure };
struct Config { int salt, spacing, range, kind; };
struct MapBatch {
    unsigned long long seed;
    Config config;
    int rx, rzBase, rzOffset, regionHeight, count;
};
struct ListBatch {
    Config config;
    int x1, z1, x2, z2, rx1, rz1, rx2, rz2, minCount, count;
};

#ifdef __CUDACC__
#define PLACEMENT_FN static __device__ __forceinline__
#else
#define PLACEMENT_FN static inline
#endif

PLACEMENT_FN unsigned int draw(unsigned long long &state)
{
    state = (state * 0x5deece66dULL + 11) & 0xffffffffffffULL;
    return (unsigned int)(state >> 17);
}

// Match the fork's fast getFeatureChunkInRegion/getLargeStructureChunkInRegion
// RNG, including the distinct power-of-two rule for uniform placement.
PLACEMENT_FN unsigned short offset(Config c, unsigned long long seed, int rx, int rz)
{
    unsigned long long state = (seed + 341873128712ULL * rx +
            132897987541ULL * rz + c.salt) ^ 0x5deece66dULL;
    unsigned int a = draw(state);
    if (c.kind == BuriedTreasure)
        return (a >> 7) < 167773u ? 0 : 0xffff; // nextFloat() < 0.01

    unsigned int b = draw(state);
    unsigned int bound = (unsigned int)c.range;
    unsigned int x, z;
    if (c.kind == Triangular)
    {
        x = ((a % bound) + (b % bound)) >> 1;
        unsigned int u = draw(state);
        unsigned int v = draw(state);
        z = ((u % bound) + (v % bound)) >> 1;
    }
    else if ((bound & (bound-1)) == 0)
    {
        x = ((unsigned long long)a * bound) >> 31;
        z = ((unsigned long long)b * bound) >> 31;
    }
    else
    {
        x = a % bound;
        z = b % bound;
    }
    return (unsigned short)(x | (z << 8));
}

PLACEMENT_FN int blockCoord(int region, int spacing, int chunk, bool treasure)
{
    return (int)(((unsigned int)region * spacing + chunk) * 16u + (treasure ? 9 : 0));
}

PLACEMENT_FN bool matches(const ListBatch &p, unsigned long long seed)
{
    int hits = 0;
    bool treasure = p.config.kind == BuriedTreasure;
    for (int rz = p.rz1; rz <= p.rz2; ++rz)
    {
        for (int rx = p.rx1; rx <= p.rx2; ++rx)
        {
            unsigned short pos = offset(p.config, seed, rx, rz);
            if (pos == 0xffff)
                continue;
            int x = blockCoord(rx, p.config.spacing, pos & 255, treasure);
            int z = blockCoord(rz, p.config.spacing, pos >> 8, treasure);
            if (x >= p.x1 && x <= p.x2 && z >= p.z1 && z <= p.z2 && ++hits >= p.minCount)
                return true;
        }
    }
    return false;
}
#undef PLACEMENT_FN
}

#ifdef __CUDACC__
extern "C" __global__ void viewerStructureRegions(cuda_structures::MapBatch p,
        const void *, unsigned short *out)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= p.count) return;
    int j = p.rzOffset + i;
    out[i] = cuda_structures::offset(p.config, p.seed,
        p.rx + j / p.regionHeight, p.rzBase + j % p.regionHeight);
}

extern "C" __global__ void viewerStructureSeeds(cuda_structures::ListBatch p,
        const unsigned long long *seeds, unsigned char *out)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < p.count) out[i] = cuda_structures::matches(p, seeds[i]);
}
#endif
#endif
