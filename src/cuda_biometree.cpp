#include "cuda_biometree.h"
#include "cubiomes/tables/btree18.h"
#include "cubiomes/tables/btree192.h"
#include "cubiomes/tables/btree19.h"
#include "cubiomes/tables/btree20.h"
#include "cubiomes/tables/btree21wd.h"
#include "cubiomes/tables/btree215.h"
#include "cubiomes/tables/btree262.h"
#include "cubiomes/tables/btree263.h"

#include "cubiomes/biomes.h"
#include <cstring>
#include <algorithm>
#include <array>

template<size_t S, size_t R, size_t N>
HostTree treeView(int order, const uint32_t (&steps)[S], const int32_t (&ranges)[R][2],
                  const uint64_t (&nodes)[N])
{
    static_assert(S <= 8 && R <= 256, "CUDA biome tree layout");
    HostTree t{};
    std::copy(steps, steps+S, t.header.steps);
    std::memcpy(t.header.ranges, ranges, sizeof(ranges));
    t.header.order = order;
    t.header.count = N;
    t.nodes = nodes;
    return t;
}

const HostTree &biomeTree(int mc)
{
    // Use the same version boundaries and tables as cubiomes' climateToBiome.
#define TABLE(v) treeView(btree##v##_order, btree##v##_steps, btree##v##_param, btree##v##_nodes)
    static const HostTree trees[] = {TABLE(18), TABLE(192), TABLE(19), TABLE(20),
        TABLE(21wd), TABLE(215), TABLE(262), TABLE(263)};
#undef TABLE
    if (mc >= MC_26_3) return trees[7];
    if (mc >= MC_26_2) return trees[6];
    if (mc >= MC_1_21_5) return trees[5];
    if (mc >= MC_1_21_4) return trees[4];
    if (mc >= MC_1_20_6) return trees[3];
    if (mc >= MC_1_19_4) return trees[2];
    if (mc >= MC_1_19_2) return trees[1];
    return trees[0];
}

namespace {
using Tree = cuda_overworld::Tree;
using Bounds = std::array<int,5>;

const int *interval(const Tree &t,uint64_t node,int axis)
{
    return t.ranges[(node>>(8*axis))&255];
}

// Only children reachable with the table's strides participate in cubiomes'
// traversal. Some version tables contain unused entries.
bool collectLeaves(const Tree &t,const uint64_t *nodes,int idx,int level,std::vector<int> &leaves)
{
    if (level >= 8) return false;
    if (!t.steps[level]) {
        if (nodes[idx] >> 56 != 255 || (!leaves.empty() && idx <= leaves.back())) return false;
        leaves.push_back(idx);
        return true;
    }
    while (t.steps[level] && idx+t.steps[level] >= t.count) {
        if (++level >= 8) return false;
    }
    int stride = t.steps[level], child = int(nodes[idx] >> 48);
    if (!stride || child <= idx || child >= t.count) return false;
    for (int i=0; i<t.order && child<t.count; ++i,child+=stride) {
        // Cubiomes never tests the root's own box. Every other pruning box
        // must enclose its descendants for an all-leaf lookup to be equivalent.
        for (int a=0; idx && a<6; ++a) {
            const int *p = interval(t,nodes[idx],a), *c = interval(t,nodes[child],a);
            if (c[0] < p[0] || c[1] > p[1]) return false;
        }
        if (!collectLeaves(t,nodes,child,level+1,leaves)) return false;
    }
    return true;
}

void fillRect(BiomeProjection &p,const Tree &t,const Bounds &lo,const Bounds &hi,
              int axis,int base,unsigned shift,unsigned leaf)
{
    if (axis == 5) {
        uint32_t &pair = p.pairs[base];
        if (((pair>>shift)&0xffff) == 0xffff)
            pair = (pair & ~(0xffffu<<shift)) | (leaf<<shift);
        return;
    }
    base *= t.axis[axis].bins;
    for (int i=lo[axis]; i<=hi[axis]; ++i)
        fillRect(p,t,lo,hi,axis+1,base+i,shift,leaf);
}
}

BiomeProjection projectBiomeTree(Tree &t,const uint64_t *nodes)
{
    t.lutSize = t.sparseCount = 0;
    std::vector<int> leaves;
    if (t.count >= 65535 || !collectLeaves(t,nodes,0,0,leaves)) return {};
    std::array<std::vector<int>,5> cuts;
    std::vector<int> planes;
    for (int idx : leaves) {
        const int *dep = interval(t,nodes[idx],4);
        if (dep[0] != dep[1] || (dep[0] != 0 && dep[0] != 10000)) {
            if (t.sparseCount == Tree::maxSparse) return {};
            t.sparse[t.sparseCount++] = idx;
            continue;
        }
        planes.push_back(idx);
        for (int a=0; a<5; ++a) {
            const int *r = interval(t,nodes[idx],a == 4 ? 5 : a);
            cuts[a].push_back(r[0]);
            cuts[a].push_back(r[1]);
        }
    }
    if (planes.empty()) return {};
    BiomeProjection result;
    size_t cells = 1;
    for (int a=0; a<5; ++a) {
        auto &v = cuts[a];
        std::sort(v.begin(),v.end());
        v.erase(std::unique(v.begin(),v.end()),v.end());
        // Separate bins for exact endpoints preserve inclusive ranges and ties.
        if (v.size() > 128 || int64_t(v.back())-v.front() > 65535) return {};
        Tree::Axis &axis = t.axis[a];
        axis = {v.front(),v.back(),int(v.size()*2-1),int(result.bins.size())};
        cells *= axis.bins;
        if (cells > 4*1024*1024) return {};
        size_t next = 0;
        for (int64_t x=axis.lo; x<=axis.hi; ++x) {
            while (v[next] < x) ++next;
            result.bins.push_back(uint8_t(next*2-(x != v[next])));
        }
    }
    result.pairs.assign(cells,UINT32_MAX);
    for (int idx : planes) {
        Bounds lo,hi;
        for (int a=0; a<5; ++a) {
            const Tree::Axis &axis = t.axis[a];
            const int *r = interval(t,nodes[idx],a == 4 ? 5 : a);
            lo[a] = result.bins[axis.offset+r[0]-axis.lo];
            hi[a] = result.bins[axis.offset+r[1]-axis.lo];
        }
        unsigned shift = interval(t,nodes[idx],4)[0] == 0 ? 0u : 16u;
        fillRect(result,t,lo,hi,0,0,shift,unsigned(idx));
    }
    t.lutSize = int(cells);
    if (t.axis[0].bins*t.axis[2].bins <= Tree::maxSignatures) {
        auto addBiome = [&](unsigned *mask,int idx) {
            int id = (nodes[idx]>>48)&255;
            if (id<64 || (id>=128 && id<192))
                mask[(id>=128 ? 2 : 0)+(id&63)/32] |= 1u<<(id&31);
        };
        for (auto &mask : t.possible) {
            std::fill(mask,mask+4,0u);
            for (int i=0; i<t.sparseCount; ++i) addBiome(mask,t.sparse[i]);
        }
        int tempStride = t.lutSize/t.axis[0].bins;
        int contStride = t.axis[3].bins*t.axis[4].bins;
        for (int key=0; key<t.lutSize; ++key) {
            unsigned *mask = t.possible[key/tempStride*t.axis[2].bins+(key/contStride)%t.axis[2].bins];
            unsigned pair = result.pairs[key];
            if ((pair&0xffff) == 0xffff || (pair>>16) == 0xffff) {
                std::fill(mask,mask+4,UINT32_MAX);
            } else {
                addBiome(mask,pair&0xffff);
                addBiome(mask,pair>>16);
            }
        }
    }
    return result;
}
