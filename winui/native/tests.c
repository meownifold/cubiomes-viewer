#include "viewer.h"
#include "tables/btree262.h"
#include "tables/btree263.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "Line %d: %s\n", __LINE__, #test); return 1; } } while (0)
#define LENGTH(array) ((int)(sizeof(array)/sizeof((array)[0])))
#define NO_TABLE 0, NULL, 0, NULL, 0, NULL, 0
#define TABLE(prefix) prefix##_order, (const int *)prefix##_steps, LENGTH(prefix##_steps), \
    &prefix##_param[0][0], LENGTH(prefix##_param), prefix##_nodes, LENGTH(prefix##_nodes)

static int check_external_table(void)
{
    int mc262 = cv_version_id("26.2"), mc263 = cv_version_id("26.3");
    enum { width = 27, height = 14, pixels = width*height };
    int actual[pixels], expected[pixels];
    uint64_t seed = (uint64_t)-3829811542736183482LL;
    CHECK(cv_configured_values(mc262, seed, 0, 0, 1, 68148, 80990, 77, 1, 1,
        NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, actual, 1, TABLE(btree263)) == 0);
    CHECK(actual[0] == 188);
    CHECK(cv_configured_values(mc262, seed, 0, 0, 1, 68148, 80990, 77, 1, 1,
        NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, actual, 1, TABLE(btree262)) == 0);
    CHECK(actual[0] != 188 && actual[0] == cv_biome_at(mc262, seed, 0, 0, 68148, 77, 80990));

    const int scales[] = {1, 4, 16, 64, 256};
    for (int s = 0; s < LENGTH(scales); s++) {
        for (int i = 0; i < 12; i++) {
            seed = seed*6364136223846793005ULL + 1;
            int x = (int)((seed >> 32) % 80000)-40000;
            int z = (int)((seed >> 16) % 80000)-40000;
            int y = (int)(seed % 384)-64;
            int scale = scales[s], large = i % 2;
            CHECK(cv_biomes(mc263, seed, 0, large, scale, x, z, y, width, height, expected, pixels) == 0);
            CHECK(cv_configured_values(mc262, seed, large, 0, scale, x, z, y, width, height,
                NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, actual, pixels, TABLE(btree263)) == 0);
            CHECK(memcmp(actual, expected, sizeof(actual)) == 0);
        }
    }
    int rules[12];
    for (int i = 0; i < 12; i += 2) { rules[i] = INT_MIN; rules[i+1] = INT_MAX; }
    CHECK(cv_configured_values(mc262, seed, 0, 0, 4, 0, 0, 64, 1, 1,
        NULL, NULL, NULL, NULL, NULL, 0, rules, 1, actual, 1, TABLE(btree263)) == 0);
    CHECK(actual[0] == 256);

    int steps[] = {1, 0}, ranges[] = {0, 0};
    uint64_t nodes[] = {1ULL << 48, 0xff02000000000000ULL, 0xff03000000000000ULL};
    CHECK(cv_configured_values(mc262, seed, 0, 0, 16, 0, 0, 64, 1, 1, NULL, NULL,
        NULL, NULL, NULL, 0, NULL, 0, actual, 1, 2, steps, 2, ranges, 1, nodes, 3) == 0);
    CHECK(actual[0] == 2);
    nodes[0] = 0;
    CHECK(cv_configured_values(mc262, seed, 0, 0, 16, 0, 0, 64, 1, 1, NULL, NULL,
        NULL, NULL, NULL, 0, NULL, 0, actual, 1, 2, steps, 2, ranges, 1, nodes, 3) == CV_INVALID);
    nodes[0] = 4ULL << 48;
    CHECK(cv_configured_values(mc262, seed, 0, 0, 16, 0, 0, 64, 1, 1, NULL, NULL,
        NULL, NULL, NULL, 0, NULL, 0, actual, 1, 2, steps, 2, ranges, 1, nodes, 3) == CV_INVALID);
    nodes[0] = 1ULL << 48;
    nodes[1] |= 1;
    CHECK(cv_configured_values(mc262, seed, 0, 0, 16, 0, 0, 64, 1, 1, NULL, NULL,
        NULL, NULL, NULL, 0, NULL, 0, actual, 1, 2, steps, 2, ranges, 1, nodes, 3) == CV_INVALID);
    return 0;
}

static int check_noise_parameters(void)
{
    enum { width = 37, height = 19, pixels = width * height };
    const int mc = cv_version_id("26.2"), channel = 0, length = 6;
    const uint64_t seed = 0xfedcba9876543210ULL;
    const uint64_t salts[] = {0x5c7e6b29735f0d7fULL, 0xf7d86f1bbc734988ULL};
    double amplitudes[16] = {1.5, 0, 1, 0, 0, 0};
    int first = -10, map[pixels], configured[pixels];
    uint8_t rendered[4*pixels];
    CHECK(cv_biomes(mc, seed, 0, 0, 16, -37, 2, 75, width, height, map, pixels) == 0);
    CHECK(cv_configured_values(mc, seed, 0, 0, 16, -37, 2, 75, width, height,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, pixels, NO_TABLE) == 0);
    CHECK(memcmp(map, configured, sizeof(map)) == 0);
    for (int layer = 1; layer <= 6; layer++) {
        CHECK(cv_configured_values(mc, seed, 0, layer, 16, -37, 2, 75, width, height,
            &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, pixels, NO_TABLE) == 0);
        CHECK(cv_render(mc, seed, 0, 0, layer, 16, -37, 2, 75, width, height, rendered, sizeof(rendered)) == 0);
        int low = cv_climate_extreme(mc, layer, 0), high = cv_climate_extreme(mc, layer, 1);
        CHECK(high > low);
        for (int i = 0; i < pixels; i++) {
            double t = (configured[i] - low) / (double)(high-low);
            int gray = t <= 0 ? 0 : t >= 1 ? 255 : (int)(255*t);
            CHECK(gray == rendered[4*i]);
        }
    }

    int base_temperature;
    CHECK(cv_climate_at(mc, seed, 0, 1, -37, 75, 2, &base_temperature) == 0);
    CHECK(cv_configured_values(mc, seed, 0, 1, 1, -37, 2, 75, 1, 1,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, 1, NO_TABLE) == 0);
    CHECK(configured[0] == base_temperature);
    first = -5;
    CHECK(cv_configured_values(mc, seed, 0, 1, 1, -37, 2, 75, 1, 1,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, 1, NO_TABLE) == 0);
    CHECK(configured[0] != base_temperature);
    CHECK(cv_configured_values(mc, seed, 0, 0, 16, -37, 2, 75, width, height,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, pixels, NO_TABLE) == 0);
    CHECK(memcmp(map, configured, sizeof(map)) != 0);

    /* The same generator must drive rule classification and base biomes. */
    int bounds[12] = {0, INT_MAX, INT_MIN, INT_MAX, INT_MIN, INT_MAX,
        INT_MIN, INT_MAX, INT_MIN, INT_MAX, INT_MIN, INT_MAX};
    int ruled[pixels];
    CHECK(cv_configured_values(mc, seed, 0, 0, 16, -37, 2, 75, width, height,
        &channel, &first, &length, amplitudes, salts, 1, bounds, 1, ruled, pixels, NO_TABLE) == 0);
    CHECK(cv_configured_values(mc, seed, 0, 1, 16, -37, 2, 75, width, height,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, map, pixels, NO_TABLE) == 0);
    int matches = 0;
    for (int i = 0; i < pixels; i++) {
        /* Coarse samples use the same unshifted coordinates in both views.
         * Keep a one-unit margin for cubiomes' float/double quantization. */
        if (map[i] > 1) { CHECK(ruled[i] == 256); matches++; }
        if (map[i] < -1) CHECK(ruled[i] == configured[i]);
    }
    CHECK(matches > 0 && matches < pixels);
    amplitudes[1] = NAN;
    CHECK(cv_configured_values(mc, seed, 0, 1, 1, 0, 0, 0, 1, 1,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, 1, NO_TABLE) == CV_INVALID);
    memset(amplitudes, 0, sizeof(amplitudes));
    CHECK(cv_configured_values(mc, seed, 0, 1, 1, 0, 0, 0, 1, 1,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, 1, NO_TABLE) == CV_INVALID);
    first = 0;
    amplitudes[1] = 1;
    CHECK(cv_configured_values(mc, seed, 0, 1, 1, 0, 0, 0, 1, 1,
        &channel, &first, &length, amplitudes, salts, 1, NULL, 0, configured, 1, NO_TABLE) == CV_INVALID);
    return 0;
}

static int check_profile_rules(void)
{
    enum { width = 19, height = 11, pixels = width * height };
    int mc = cv_version_id("26.2");
    int base[pixels], custom[pixels], rules[24];
    const int scales[] = {1, 4, 16, 64, 256};
    for (int i = 0; i < 24; i += 2) {
        rules[i] = INT_MIN;
        rules[i+1] = INT_MAX;
    }
    /* Nonmatching rule, then an overlapping catch-all, then two catch-alls.
     * A fallback must preserve native generation, including scale 1 Voronoi. */
    rules[0] = INT_MAX;
    for (int s = 0; s < 5; s++) {
        int scale = scales[s];
        CHECK(cv_biomes(mc, 1234, 0, 1, scale, -12345, 4578, -51, width, height, base, pixels) == 0);
        CHECK(cv_biomes_with_rules(mc, 1234, 1, scale, -12345, 4578, -51, width, height, rules, 1, custom, pixels) == 0);
        CHECK(memcmp(base, custom, sizeof(base)) == 0);
        CHECK(cv_biomes_with_rules(mc, 1234, 1, scale, -12345, 4578, -51, width, height, rules, 2, custom, pixels) == 0);
        for (int i = 0; i < pixels; i++) CHECK(custom[i] == 257);
    }
    rules[0] = INT_MIN;
    CHECK(cv_biomes_with_rules(mc, 1234, 0, 4, 0, 0, 63, 1, 1, rules, 2, custom, 1) == 0);
    CHECK(custom[0] == 256);
    /* Biome selection depends on sampled altitude even under the same X/Z. */
    rules[8] = 0;
    CHECK(cv_biomes_with_rules(mc, 1234, 0, 4, 0, 0, -64, 1, 1, rules, 1, custom, 1) == 0);
    CHECK(custom[0] == 256);
    CHECK(cv_biomes_with_rules(mc, 1234, 0, 4, 0, 0, 319, 1, 1, rules, 1, custom, 1) == 0);
    CHECK(custom[0] < 256);
    rules[8] = 1;
    rules[9] = 0;
    CHECK(cv_biomes_with_rules(mc, 0, 0, 1, 0, 0, 0, 1, 1, rules, 1, custom, 1) == CV_INVALID);
    CHECK(cv_biomes_with_rules(mc, 0, 0, 1, 0, 0, 0, 1, 1, NULL, 257, custom, 1) == CV_INVALID);
    return 0;
}

int main(void)
{
    int latest = cv_version_id("26.3"), old = cv_version_id("1.16.5");
    CHECK(latest > old && cv_version_id("unknown") == 0);
    for (int mc = 1; mc <= cv_version_count(); mc++) CHECK(cv_version_id(cv_version_name(mc)) == mc);

    /* Independent fixtures also exercised by the vendored cubiomes tests. */
    CHECK(cv_biome_at(latest, (uint64_t)-3829811542736183482LL, 0, 0, 68148, 77, 80990) == 188);
    CHECK(strcmp(cv_biome_name(latest, 188), "dappled_forest") == 0);
    CHECK(cv_biome_available(latest, 0, 188));
    CHECK(!cv_biome_available(old, 0, 188));
    CHECK(!cv_biome_available(latest, 1, 188));
    CHECK(cv_biome_available(cv_version_id("Beta 1.7"), -1, 8));
    int id;
    CHECK(cv_biomes(old, 1437905338718953247ULL, 0, 0, 4, -14, -6, 0, 1, 1, &id, 1) == 0);
    CHECK(id == 46);
    CHECK(cv_biomes(old, 1551515151585454ULL, -1, 0, 4, 45, 52, 0, 1, 1, &id, 1) == 0);
    CHECK(id == 171);
    CHECK(cv_biome_at(old, 1551515151585454ULL, 1, 0, 10000, 0, 10000) == 43);

    uint8_t bgra[4];
    CHECK(cv_render(old, 1551515151585454ULL, -1, 0, 0, 4, 45, 52, 0, 1, 1, bgra, 4) == 0);
    CHECK((bgra[2] << 16 | bgra[1] << 8 | bgra[0]) == cv_biome_color(171) && bgra[3] == 255);
    CHECK(cv_render(old, 0, 0, 0, 0, 4, 0, 0, 0, INT_MAX, 1, bgra, 4) == CV_INVALID);
    CHECK(cv_render(old, 0, 0, 0, 1, 4, 0, 0, 0, 1, 1, bgra, 4) == CV_UNSUPPORTED);
    CHECK(cv_render(latest, 0, 0, 0, 0, 256, INT_MIN, 0, 0, 1, 1, bgra, 4) == CV_INVALID);
    CHECK(cv_render(latest, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, bgra, 3) == CV_INVALID);
    for (int layer = 1; layer <= 6; layer++) {
        CHECK(cv_render(latest, 47, 0, 0, layer, 1, -77, -255, -12, 1, 1, bgra, 4) == 0);
        CHECK(bgra[0] == bgra[1] && bgra[1] == bgra[2] && bgra[3] == 255);
        CHECK(cv_climate_at(latest, 47, 0, layer, -77, -12, -255, &id) == 0);
    }

    CvPos point;
    int portal = 12;
    CHECK(strcmp(cv_structure_name(old, -1, portal), "ruined_portal_nether") == 0);
    CHECK(cv_structure_name(old, 0, portal) == NULL);
    CHECK(cv_structures(old, 1551515151585454ULL, -1, 0, portal, 528, 160, 528, 160, &point, 1) == 1);
    CHECK(point.x == 528 && point.z == 160);
    CHECK(cv_structures(old, 1551515151585454ULL, -1, 0, portal, 528, 160, 528, 160, NULL, 0) == 1);
    CHECK(cv_structures(old, 0, -1, 0, portal, -30000000, -30000000, 30000000, 30000000, &point, 1) == CV_REGION_LIMIT);
    CHECK(check_profile_rules() == 0);
    CHECK(check_noise_parameters() == 0);
    CHECK(check_external_table() == 0);
    return 0;
}
