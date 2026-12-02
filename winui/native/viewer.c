#include "viewer.h"
#include "biome_table.h"

#include "finders.h"
#include "util.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static int valid_version(int mc)
{
    return mc >= MC_B1_7 && mc <= MC_NEWEST;
}

static int world_status(int mc, int dim, int large)
{
    if (!valid_version(mc) || dim < DIM_NETHER || dim > DIM_END || (large != 0 && large != 1))
        return CV_INVALID;
    if (dim == DIM_END && mc < MC_1_0)
        return CV_UNSUPPORTED;
    return CV_OK;
}

static int valid_coordinate(int64_t block)
{
    return block >= -30000000 && block <= 30000000;
}

static int map_status(int mc, int dim, int large, int scale, int x, int z, int y,
    int width, int height)
{
    int status = world_status(mc, dim, large);
    if (status != CV_OK)
        return status;
    if (scale != 1 && scale != 4 && scale != 16 && scale != 64 && scale != 256)
        return CV_INVALID;
    if (width < 1 || width > 2048 || height < 1 || height > 2048 || y < -2048 || y > 2047)
        return CV_INVALID;
    if (!valid_coordinate((int64_t)x * scale) || !valid_coordinate((int64_t)z * scale) ||
        !valid_coordinate(((int64_t)x + width - 1) * scale) ||
        !valid_coordinate(((int64_t)z + height - 1) * scale))
        return CV_INVALID;
    return CV_OK;
}

int cv_version_count(void)
{
    return MC_NEWEST;
}

const char *cv_version_name(int mc)
{
    return valid_version(mc) ? mc2str(mc) : NULL;
}

int cv_version_id(const char *name)
{
    return name ? str2mc(name) : MC_UNDEF;
}

int cv_supports_climate(int mc, int dim)
{
    return valid_version(mc) && mc >= MC_1_18 && dim == DIM_OVERWORLD;
}

const char *cv_biome_name(int mc, int biome)
{
    return valid_version(mc) && biome >= 0 && biome <= 255 ? biome2str(mc, biome) : NULL;
}

int cv_biome_color(int biome)
{
    unsigned char colors[256][3];
    if (biome < 0 || biome > 255)
        return CV_INVALID;
    initBiomeColors(colors);
    return colors[biome][0] << 16 | colors[biome][1] << 8 | colors[biome][2];
}

int cv_biome_available(int mc, int dim, int biome)
{
    if (world_status(mc, dim, 0) != CV_OK || biome < 0 || biome > 255)
        return 0;
    if (dim == DIM_OVERWORLD)
        return isOverworld(mc, biome);
    if (dim == DIM_NETHER && mc < MC_1_16_1)
        return biome == nether_wastes;
    return biomeExists(mc, biome) && getDimension(biome) == dim;
}

int cv_climate_extreme(int mc, int layer, int maximum)
{
    if (!cv_supports_climate(mc, DIM_OVERWORLD) || layer < 1 || layer > NP_MAX ||
        (maximum != 0 && maximum != 1))
        return 0;
    return getBiomeParaExtremes(mc)[(layer - 1)*2 + maximum];
}

static int generate_cells(Generator *g, Range r, int **result)
{
    int *cache = allocCache(g, r);
    if (!cache)
        return CV_GENERATION_FAILED;
    if (genBiomes(g, cache, r) != 0) {
        free(cache);
        return CV_GENERATION_FAILED;
    }
    *result = cache;
    return CV_OK;
}

static int generate_map(int mc, uint64_t seed, int dim, int large, int layer,
    int scale, int x, int z, int y, int width, int height, int **result)
{
    int status = map_status(mc, dim, large, scale, x, z, y, width, height);
    if (status != CV_OK)
        return status;
    if (layer < 0 || layer > NP_MAX)
        return CV_INVALID;
    if (layer && !cv_supports_climate(mc, dim))
        return CV_UNSUPPORTED;

    Generator g;
    setupGenerator(&g, mc, large | FORCE_OCEAN_VARIANTS);
    applySeed(&g, dim, seed);
    if (layer)
        setClimateParaSeed(&g.bn, seed, large, layer - 1, -1);
    Range r = {scale, x, z, width, height, scale == 1 ? y : floordiv(y, 4), 1};
    return generate_cells(&g, r, result);
}

int cv_render(int mc, uint64_t seed, int dim, int large, int layer, int scale,
    int cell_x, int cell_z, int block_y, int width, int height, uint8_t *bgra, int byte_count)
{
    if (!bgra || width < 1 || width > 2048 || height < 1 || height > 2048 ||
        byte_count < width * height * 4)
        return CV_INVALID;
    int *values;
    int status = generate_map(mc, seed, dim, large, layer, scale, cell_x, cell_z,
        block_y, width, height, &values);
    if (status != CV_OK)
        return status;

    if (layer == 0) {
        unsigned char colors[256][3];
        initBiomeColors(colors);
        for (int i = 0; i < width * height; i++) {
            int id = values[i];
            if (id < 0 || id > 255) {
                free(values);
                return CV_GENERATION_FAILED;
            }
            uint8_t *pixel = bgra + 4*i;
            pixel[0] = colors[id][2];
            pixel[1] = colors[id][1];
            pixel[2] = colors[id][0];
            pixel[3] = 255;
        }
    } else {
        const int *range = getBiomeParaExtremes(mc) + 2*(layer - 1);
        for (int i = 0; i < width * height; i++) {
            double level = (values[i] - range[0]) / (double)(range[1] - range[0]);
            uint8_t gray = level <= 0 ? 0 : level >= 1 ? 255 : (uint8_t)(255 * level);
            uint8_t *pixel = bgra + 4*i;
            pixel[0] = pixel[1] = pixel[2] = gray;
            pixel[3] = 255;
        }
    }
    free(values);
    return CV_OK;
}

int cv_biomes(int mc, uint64_t seed, int dim, int large, int scale,
    int cell_x, int cell_z, int block_y, int width, int height, int *ids, int capacity)
{
    if (!ids || (int64_t)width * height > capacity)
        return CV_INVALID;
    int *values;
    int status = generate_map(mc, seed, dim, large, 0, scale, cell_x, cell_z,
        block_y, width, height, &values);
    if (status == CV_OK) {
        memcpy(ids, values, (size_t)width * height * sizeof(*ids));
        free(values);
    }
    return status;
}

static int apply_rules(const int64_t climate[NP_MAX], const int *bounds, int count, int fallback)
{
    for (int rule = 0; rule < count; rule++, bounds += NP_MAX*2) {
        int param = 0;
        for (; param < NP_MAX; param++) {
            if (climate[param] < bounds[param*2] || climate[param] > bounds[param*2 + 1])
                break;
        }
        if (param == NP_MAX)
            return 256 + rule;
    }
    return fallback;
}

/* Match genBiomeNoiseScaled's three sampling modes, including its unshifted
 * preview for scales above 1:4. The 1:1 view uses the actual Voronoi source
 * at each block, so rules and built-in biomes share boundaries. */
static int generate_custom_biomes(const Generator *g, Range r, const CvBiomeTable *table,
    const int *bounds, int rule_count, int *ids)
{
    Range src = r.scale == 1 ? getVoronoiSrcRange(r) : r;
    int *samples = ids;
    if (r.scale == 1) {
        samples = malloc((size_t)src.sx * src.sy * src.sz * sizeof(*samples));
        if (!samples)
            return CV_GENERATION_FAILED;
    }
    int step = r.scale > 4 ? r.scale / 4 : 1;
    uint64_t biome_tree_cursor = 0;
    int external_cursor = -1;
    uint32_t flags = r.scale > 4 ? SAMPLE_NO_SHIFT : 0;
    if (table)
        flags |= SAMPLE_NO_BIOME;
    for (int y = 0; y < src.sy; y++) {
        for (int z = 0; z < src.sz; z++) {
            for (int x = 0; x < src.sx; x++) {
                int64_t climate[NP_MAX];
                int biome = sampleBiomeNoise(&g->bn, climate, (src.x+x)*step + step/2,
                    src.y+y, (src.z+z)*step + step/2,
                    r.scale > 4 ? &biome_tree_cursor : NULL, flags);
                if (table)
                    biome = cv_table_biome(table, climate, r.scale > 4 ? &external_cursor : NULL);
                samples[(y*src.sz + z)*src.sx + x] = apply_rules(climate, bounds, rule_count, biome);
            }
        }
    }
    if (r.scale == 1) {
        for (int z = 0; z < r.sz; z++) {
            for (int x = 0; x < r.sx; x++) {
                int sx, sy, sz;
                voronoiAccess3D(g->sha, r.x+x, r.y, r.z+z, &sx, &sy, &sz);
                ids[z*r.sx + x] = samples[((sy-src.y)*src.sz + sz-src.z)*src.sx + sx-src.x];
            }
        }
        free(samples);
    }
    return CV_OK;
}

static int configure_noise(Generator *g, const int *channels, const int *first_octaves,
    const int *lengths, const double *amplitudes, const uint64_t *salts, int count,
    PerlinNoise *storage)
{
    unsigned used_channels = 0;
    Xoroshiro world_rng;
    xSetSeed(&world_rng, g->seed);
    uint64_t world_lo = xNextLong(&world_rng);
    uint64_t world_hi = xNextLong(&world_rng);
    for (int i = 0; i < count; i++) {
        int channel = channels[i], first = first_octaves[i], len = lengths[i];
        if (channel < 0 || channel >= NP_MAX || (used_channels & (1u << channel)) ||
            first < -16 || first > 0 || len < 1 || len > 16)
            return CV_INVALID;
        used_channels |= 1u << channel;
        const double *amp = amplitudes + 16*i;
        int active = 0;
        for (int j = 0; j < len; j++) {
            if (!(amp[j] >= 0 && amp[j] <= 16))
                return CV_INVALID;
            if (amp[j] != 0) {
                if (first + j > 0)
                    return CV_INVALID;
                active++;
            }
        }
        if (!active)
            return CV_INVALID;
        Xoroshiro channel_rng = {world_lo ^ salts[2*i], world_hi ^ salts[2*i+1]};
        xDoublePerlinInit(&g->bn.climate[channel], &channel_rng, storage + 32*i, amp, first, len, -1);
    }
    return CV_OK;
}

int cv_configured_values(int mc, uint64_t seed, int large, int layer, int scale,
    int cell_x, int cell_z, int block_y, int width, int height,
    const int *channels, const int *first_octaves, const int *lengths,
    const double *amplitudes, const uint64_t *salts, int noise_count,
    const int *bounds, int rule_count, int *values, int capacity,
    int order, const int *steps, int step_count, const int *params, int param_count,
    const uint64_t *nodes, int node_count)
{
    int status = map_status(mc, DIM_OVERWORLD, large, scale, cell_x, cell_z, block_y, width, height);
    if (status != CV_OK)
        return status;
    if (!cv_supports_climate(mc, DIM_OVERWORLD))
        return CV_UNSUPPORTED;
    if (!values || width*height > capacity || rule_count < 0 || rule_count > 256 ||
        (rule_count && !bounds) || layer < 0 || layer > NP_MAX ||
        noise_count < 0 || noise_count > NP_MAX ||
        (noise_count && (!channels || !first_octaves || !lengths || !amplitudes || !salts)))
        return CV_INVALID;
    for (int i = 0; i < rule_count * NP_MAX * 2; i += 2) {
        if (bounds[i] > bounds[i+1])
            return CV_INVALID;
    }
    CvBiomeTable table = {order, steps, step_count, params, param_count, nodes, node_count};
    int has_table = order || step_count || param_count || node_count;
    if (has_table && !cv_table_valid(&table))
        return CV_INVALID;

    Generator g;
    setupGenerator(&g, mc, large);
    applySeed(&g, DIM_OVERWORLD, seed);
    PerlinNoise *storage = NULL;
    if (noise_count) {
        storage = malloc((size_t)noise_count * 32 * sizeof(*storage));
        if (!storage)
            return CV_GENERATION_FAILED;
        status = configure_noise(&g, channels, first_octaves, lengths, amplitudes, salts, noise_count, storage);
    }
    if (status == CV_OK) {
        Range r = {scale, cell_x, cell_z, width, height, scale == 1 ? block_y : floordiv(block_y, 4), 1};
        if (layer == 0 && (has_table || rule_count)) {
            status = generate_custom_biomes(&g, r, has_table ? &table : NULL, bounds, rule_count, values);
        } else {
            g.bn.nptype = layer - 1;
            int *cache;
            status = generate_cells(&g, r, &cache);
            if (status == CV_OK) {
                memcpy(values, cache, (size_t)width * height * sizeof(*values));
                free(cache);
            }
        }
    }
    free(storage);
    return status;
}

int cv_biomes_with_rules(int mc, uint64_t seed, int large, int scale, int cell_x,
    int cell_z, int block_y, int width, int height, const int *bounds, int rule_count,
    int *ids, int capacity)
{
    return cv_configured_values(mc, seed, large, 0, scale, cell_x, cell_z, block_y, width, height,
        NULL, NULL, NULL, NULL, NULL, 0, bounds, rule_count, ids, capacity,
        0, NULL, 0, NULL, 0, NULL, 0);
}

int cv_biome_at(int mc, uint64_t seed, int dim, int large, int x, int y, int z)
{
    int id;
    return cv_biomes(mc, seed, dim, large, 1, x, z, y, 1, 1, &id, 1) == CV_OK ? id : -1;
}

int cv_climate_at(int mc, uint64_t seed, int large, int layer, int x, int y, int z, int *value)
{
    if (!value || layer < 1 || layer > NP_MAX)
        return CV_INVALID;
    int *sample;
    int status = generate_map(mc, seed, DIM_OVERWORLD, large, layer, 1, x, z, y, 1, 1, &sample);
    if (status == CV_OK) {
        *value = sample[0];
        free(sample);
    }
    return status;
}

int cv_structure_type_count(void)
{
    return FEATURE_NUM;
}

const char *cv_structure_name(int mc, int dim, int type)
{
    if (world_status(mc, dim, 0) != CV_OK)
        return NULL;
    if (type == Stronghold)
        return mc >= MC_B1_8 && dim == DIM_OVERWORLD ? struct2str(type) : NULL;
    StructureConfig config;
    if (!getStructureConfig(type, mc, &config) || config.dim != dim || config.regionSize <= 0)
        return NULL;
    return struct2str(type);
}

static int inside(Pos p, int x0, int z0, int x1, int z1)
{
    return p.x >= x0 && p.x <= x1 && p.z >= z0 && p.z <= z1;
}

int cv_structures(int mc, uint64_t seed, int dim, int large, int type,
    int min_x, int min_z, int max_x, int max_z, CvPos *points, int capacity)
{
    if (world_status(mc, dim, large) != CV_OK || capacity < 0 || capacity == INT_MAX ||
        (!points && capacity) || min_x > max_x || min_z > max_z ||
        !valid_coordinate(min_x) || !valid_coordinate(min_z) ||
        !valid_coordinate(max_x) || !valid_coordinate(max_z))
        return CV_INVALID;
    if (!cv_structure_name(mc, dim, type))
        return CV_UNSUPPORTED;

    Generator g;
    setupGenerator(&g, mc, large);
    applySeed(&g, dim, seed);
    int count = 0;
    if (type == Stronghold) {
        StrongholdIter sh;
        initFirstStronghold(&sh, mc, seed);
        int total = mc >= MC_1_9 ? 128 : 3;
        for (int i = 0; i < total; i++) {
            /* Modern rings advance independently of the biome search RNG. */
            int nearby = inside(sh.nextapprox, min_x-128, min_z-128, max_x+128, max_z+128);
            nextStronghold(&sh, mc > MC_1_19_2 && !nearby ? NULL : &g);
            if (nearby && inside(sh.pos, min_x, min_z, max_x, max_z)) {
                if (count == capacity)
                    return capacity + 1;
                points[count++] = (CvPos){sh.pos.x, sh.pos.z};
            }
        }
        return count;
    }

    StructureConfig config;
    getStructureConfig(type, mc, &config);
    int region = config.regionSize * 16;
    int rx0 = floordiv(min_x, region), rx1 = floordiv(max_x, region);
    int rz0 = floordiv(min_z, region), rz1 = floordiv(max_z, region);
    if ((int64_t)(rx1-rx0+1) * (rz1-rz0+1) > 65536)
        return CV_REGION_LIMIT;
    SurfaceNoise end_surface;
    if (type == End_City)
        initSurfaceNoise(&end_surface, DIM_END, seed);
    for (int rz = rz0; rz <= rz1; rz++) {
        for (int rx = rx0; rx <= rx1; rx++) {
            Pos p;
            if (!getStructurePos(type, mc, seed, rx, rz, &p) ||
                !inside(p, min_x, min_z, max_x, max_z) ||
                !isViableStructurePos(type, &g, p.x, p.z, 0))
                continue;
            if (type == End_City && !isViableEndCityTerrain(&g, &end_surface, p.x, p.z))
                continue;
            if (!isViableStructureTerrain(type, &g, p.x, p.z))
                continue;
            if (count == capacity)
                return capacity + 1;
            points[count++] = (CvPos){p.x, p.z};
        }
    }
    return count;
}
