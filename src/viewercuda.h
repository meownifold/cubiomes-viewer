#ifndef VIEWERCUDA_H
#define VIEWERCUDA_H

#include "cubiomes/finders.h"
#include <stddef.h>
#include <atomic>

// Opt-in is per launch. Checking it never loads the CUDA driver.
bool viewerCudaEnabled();
void setViewerCudaEnabled(bool enabled);
const char *viewerCudaStatus();

// Synchronous, serialized batches. Each kernel takes (params, input, output)
// and uses 128 threads per block. On failure the caller recomputes the batch.
bool viewerCudaRun(const char *entry, unsigned int threads, void *params,
        const void *input, size_t inputBytes, void *output, size_t outputBytes);

bool cudaSupportsStructure(int type, int mc);
bool cudaStructureSeedMask(const uint64_t *seeds, int n, const StructureConfig &sc,
        int x1, int z1, int x2, int z2, int minCount, unsigned char *mask);
// One packed pair of chunk offsets per region in X-major, then Z order.
// 0xffff marks a region without a candidate. Treasure is at block (9,9).
bool cudaStructureOffsets(uint64_t seed, const StructureConfig &sc, int rx,
        int rzBase, int rzOffset, int regionHeight, int count, unsigned short *offsets);

enum class ClimatePrecision { Exact, Mixed, Checked, Queued };
struct CudaPrecisionStats { uint64_t columns, recomputed; };
void setViewerCudaPrecisionStats(bool enabled);
CudaPrecisionStats viewerCudaPrecisionStats();
void setViewerMapPrecision(ClimatePrecision precision);
ClimatePrecision viewerMapPrecision();
// ids must be a full cubiomes allocCache(g, r) allocation.
bool cudaOverworldBiomeTile(const Generator &g, Range r, int *ids,
        ClimatePrecision precision = ClimatePrecision::Exact);
// Evaluate each block at floor(Viewer Y~). Optional heights use the same layout.
bool cudaOverworldSurfaceTile(const Generator &g, Range r, int *ids, int *heights = nullptr,
        ClimatePrecision precision = ClimatePrecision::Exact);
// Per-biome minimum centered square side, or INT_MAX for an absent biome.
bool cudaOverworldBiomeMinima(const Generator &g, Range r, Pos center, bool surface,
        ClimatePrecision precision, int minSide[256]);
bool cudaMayContainBiomes(const Generator &g, Range r,const unsigned required[4],bool &possible);
bool cudaCheckBiomeFilter(const Generator &g, Range r, const BiomeFilter &filter,
        const std::atomic_bool *stop, bool &matches);

#endif
