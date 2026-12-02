#ifndef VIEWER_CUDA_BIOMES_H
#define VIEWER_CUDA_BIOMES_H

#include "cubiomes/generator.h"

bool cudaEndBiomeTile(const Generator &g, Range r, int *ids);

#endif
