// Compile this module instead of viewer_scan.cu for the tree differential test.
#include "../src/viewer_scan.cu"

extern "C" __global__ void testClimatePoints(int count,const unsigned char *data,int *ids)
{
    int i = blockIdx.x*blockDim.x+threadIdx.x;
    if (i >= count) return;
    const auto *tree = reinterpret_cast<const cuda_overworld::Tree*>(data+8);
    const auto *points = reinterpret_cast<const int*>(data+*reinterpret_cast<const unsigned*>(data));
    ids[i] = cuda_overworld::climateToId(*tree,points+6*i);
}
