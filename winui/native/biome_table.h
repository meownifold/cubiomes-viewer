#pragma once
#include <stdint.h>

typedef struct {
    int order;
    const int *steps;
    int step_count;
    const int *params;
    int param_count;
    const uint64_t *nodes;
    int node_count;
} CvBiomeTable;

int cv_table_valid(const CvBiomeTable *table);
/* Pass NULL for exact per-point search, or a leaf index initially set to -1
 * to enable cubiomes' strict-distance tie retention during coarse previews. */
int cv_table_biome(const CvBiomeTable *table, const int64_t climate[6], int *cursor);
