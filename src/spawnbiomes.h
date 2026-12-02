#ifndef SPAWNBIOMES_H
#define SPAWNBIOMES_H

#include "viewercuda.h"
#include <array>

struct SpawnBiomeResult {
    Pos spawn;
    std::array<int, 256> minSide; // INT_MAX if the biome is absent
    bool usedCpu = false;
    bool usedCuda = false;
    bool ruledOut = false; // the exact climate bounds excluded at least one target
};

bool isSpawnBiomeTarget(int mc, int id);
bool genEstimatedSurface(const Generator &g, Range r, int *ids, int *heights = nullptr);
bool scanSpawnBiomes(uint64_t seed, int mc, int side, bool surface, bool useCuda,
        ClimatePrecision precision, SpawnBiomeResult &result, bool matchesOnly = false);

#endif
