#ifndef CUDA_BIOMETREE_H
#define CUDA_BIOMETREE_H
#include "cuda_overworld.cuh"
#include <cstdint>
#include <vector>

struct HostTree {
    cuda_overworld::Tree header{};
    const uint64_t *nodes;
};
const HostTree &biomeTree(int mc);

struct BiomeProjection {
    std::vector<uint32_t> pairs;
    std::vector<uint8_t> bins;
};

// Construct an exact horizontal lookup for the depth-0 and depth-10000
// leaves. An unsupported tree or an uncovered bin uses the original search.
BiomeProjection projectBiomeTree(cuda_overworld::Tree &tree,const uint64_t *nodes);
#endif
