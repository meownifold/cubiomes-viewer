#include "biome_table.h"
#include <stddef.h>

static int interval(uint64_t node, int axis)
{
    return (node >> (8*axis)) & 0xff;
}

/* A partial final subtree uses the largest stride that still fits. A valid
 * layout has a zero at leaf depth, and a positive stride at internal nodes. */
static int child_depth(const CvBiomeTable *table, int index, int depth)
{
    while (table->steps[depth] >= table->node_count - index)
        depth++;
    return depth;
}

static int validate_node(const CvBiomeTable *table, int index, int depth, int parent, int *next)
{
    /* The next expected preorder index also rejects cycles, shared children,
     * skipped slots and overlap without an allocation proportional to depth. */
    if (index != *next || depth >= table->step_count)
        return 0;
    (*next)++;
    uint64_t node = table->nodes[index];
    for (int axis = 0; axis < 6; axis++) {
        int pair = interval(node, axis);
        if (pair >= table->param_count)
            return 0;
        if (parent > 0) {
            int outer = interval(table->nodes[parent], axis);
            if (table->params[2*pair] < table->params[2*outer] ||
                table->params[2*pair+1] > table->params[2*outer+1])
                return 0;
        }
    }
    if (table->steps[depth] == 0)
        return (node >> 56) == 0xff;
    int first = (int)(node >> 48);
    if (first != index + 1 || first >= table->node_count)
        return 0;
    depth = child_depth(table, index, depth);
    int step = table->steps[depth];
    if (step == 0)
        return 0;
    int child = first;
    for (int i = 0; i < table->order && child < table->node_count; i++, child += step) {
        if (!validate_node(table, child, depth+1, index, next))
            return 0;
    }
    return 1;
}

int cv_table_valid(const CvBiomeTable *table)
{
    if (!table->steps || !table->params || !table->nodes ||
        table->order < 2 || table->order > 16 || table->step_count < 1 || table->step_count > 16 ||
        table->param_count < 1 || table->param_count > 256 ||
        table->node_count < 1 || table->node_count > 0xff00)
        return 0;
    if (table->steps[table->step_count-1] != 0)
        return 0;
    for (int i = table->step_count-2; i >= 0; i--) {
        if (table->steps[i] != (int64_t)table->steps[i+1]*table->order + 1)
            return 0;
    }
    for (int i = 0; i < table->param_count; i++) {
        int low = table->params[2*i], high = table->params[2*i+1];
        if (low > high || low < -1000000 || high > 1000000)
            return 0;
    }
    int next = 0;
    return validate_node(table, 0, 0, -1, &next) && next == table->node_count;
}

static uint64_t distance(const CvBiomeTable *table, const int64_t climate[6], int index)
{
    uint64_t total = 0;
    uint64_t node = table->nodes[index];
    for (int axis = 0; axis < 6; axis++) {
        const int *range = table->params + 2*interval(node, axis);
        int64_t q = climate[axis];
        uint64_t d = q < range[0] ? range[0]-q : q > range[1] ? q-range[1] : 0;
        total += d*d;
    }
    return total;
}

static void nearest(const CvBiomeTable *table, const int64_t climate[6], int index,
    int depth, uint64_t *best_distance, int *best)
{
    depth = child_depth(table, index, depth);
    int step = table->steps[depth];
    int child = (int)(table->nodes[index] >> 48);
    for (int i = 0; i < table->order && child < table->node_count; i++, child += step) {
        uint64_t d = distance(table, climate, child);
        if (d >= *best_distance)
            continue;
        if (table->nodes[child] >> 56 == 0xff) {
            *best_distance = d;
            *best = child;
        } else {
            nearest(table, climate, child, depth+1, best_distance, best);
        }
    }
}

int cv_table_biome(const CvBiomeTable *table, const int64_t climate[6], int *cursor)
{
    int best = cursor ? *cursor : -1;
    uint64_t best_distance = best >= 0 ? distance(table, climate, best) : UINT64_MAX;
    if (table->node_count == 1)
        best = 0;
    else
        nearest(table, climate, 0, 0, &best_distance, &best);
    if (cursor)
        *cursor = best;
    return (table->nodes[best] >> 48) & 0xff;
}
