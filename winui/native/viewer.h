#pragma once
#include <stdint.h>

#if defined(_WIN32) && defined(CV_BUILD_DLL)
#define CV_API __declspec(dllexport)
#elif defined(_WIN32)
#define CV_API __declspec(dllimport)
#else
#define CV_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum CvStatus {
    CV_OK = 0,
    CV_INVALID = -1,
    CV_UNSUPPORTED = -2,
    CV_GENERATION_FAILED = -3,
    CV_REGION_LIMIT = -4
};

typedef struct { int x, z; } CvPos;

/* Version IDs are local to the compiled cubiomes revision. Persist names only.
 * All returned strings are static UTF-8 and remain owned by the DLL. */
CV_API int cv_version_count(void);
CV_API const char *cv_version_name(int mc);
CV_API int cv_version_id(const char *name);
CV_API int cv_supports_climate(int mc, int dim);
CV_API const char *cv_biome_name(int mc, int biome);
CV_API int cv_biome_color(int biome);
CV_API int cv_biome_available(int mc, int dim, int biome);

/* Origins use cells of scale 1/4/16/64/256. Y is always a block coordinate.
 * Layer 0 is the biome map. Layers 1..6 are the full-octave Qt viewer
 * temperature, humidity, continentalness, erosion, depth and weirdness maps.
 * Pixels/IDs are row-major, with north at the top. */
CV_API int cv_render(int mc, uint64_t seed, int dim, int large, int layer, int scale,
    int cell_x, int cell_z, int block_y, int width, int height, uint8_t *bgra, int byte_count);
CV_API int cv_biomes(int mc, uint64_t seed, int dim, int large, int scale,
    int cell_x, int cell_z, int block_y, int width, int height, int *ids, int capacity);
/* Each ordered rule holds six inclusive min/max pairs in climate parameter
 * order, in units of 1/10000. A match emits 256 + the first matching index. */
CV_API int cv_biomes_with_rules(int mc, uint64_t seed, int large, int scale,
    int cell_x, int cell_z, int block_y, int width, int height,
    const int *bounds, int rule_count, int *ids, int capacity);
/* Modern Overworld only. Each Double Perlin override has a unique channel
 * (0 temperature, 1 humidity, 2 continentalness, 3 erosion, 4 offset,
 * 5 weirdness), a first octave, a length, 16 amplitude slots and two salts.
 * Salts are the two big-endian words of the noise resource name's MD5.
 * Layer 0 yields biome IDs; layers 1..6 yield climate in units of 1/10000.
 * Optional biome tables use cubiomes' packed six-axis preorder layout.
 * param_count counts pairs (params has 2*param_count entries). Set order
 * and all table counts to zero to retain the selected generator's table. */
CV_API int cv_configured_values(int mc, uint64_t seed, int large, int layer, int scale,
    int cell_x, int cell_z, int block_y, int width, int height,
    const int *channels, const int *first_octaves, const int *lengths,
    const double *amplitudes, const uint64_t *salts, int noise_count,
    const int *bounds, int rule_count, int *values, int capacity,
    int order, const int *steps, int step_count, const int *params, int param_count,
    const uint64_t *nodes, int node_count);
CV_API int cv_climate_extreme(int mc, int layer, int maximum);
CV_API int cv_biome_at(int mc, uint64_t seed, int dim, int large, int x, int y, int z);
/* The sampled climate value uses cubiomes' units of 1/10000. */
CV_API int cv_climate_at(int mc, uint64_t seed, int large, int layer,
    int x, int y, int z, int *value);

CV_API int cv_structure_type_count(void);
CV_API const char *cv_structure_name(int mc, int dim, int type);
/* Rectangle endpoints are inclusive block coordinates. Returns number written,
 * capacity+1 on truncation, or a negative CvStatus. */
CV_API int cv_structures(int mc, uint64_t seed, int dim, int large, int type,
    int min_x, int min_z, int max_x, int max_z, CvPos *points, int capacity);

#ifdef __cplusplus
}
#endif
