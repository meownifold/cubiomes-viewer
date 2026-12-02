#ifndef CUDA_CLIMATE_CUH
#define CUDA_CLIMATE_CUH

#ifndef __CUDACC__
#include <cmath>
#endif

// Packed by the host from the seed-initialized cubiomes DoublePerlinNoise.
// Indices into the octave array replace its host pointers.
namespace cuda_climate {
struct Octave {
    double x, y, z, amplitude, frequency;
    double yFraction, yFade;
    float yFade32;
    unsigned char perm[257];
    unsigned short yRows[257]; // the two adjacent permutation rows on the Y=0 slice
};
struct Noise {
    double amplitude;
    int start, split, end;
    float error;
};
enum { temperature, humidity, continentalness, erosion, shift, weirdness, noiseCount };
struct Seed {
    Noise noise[noiseCount];
    Octave octaves[46];
};
struct Sample { float t, h, c, e, w; };

#ifdef __CUDACC__
static __host__ __device__ inline
#else
static inline
#endif
float fade(float t)
{
    // The polynomial is symmetric. Evaluating on [0, 0.5] avoids losing
    // precision near the right edge of a lattice cell.
    float u = t > 0.5f ? 1.0f-t : t;
    float f = u*u*u * fmaf(u, fmaf(6.0f, u, -15.0f), 10.0f);
    return t > 0.5f ? 1.0f-f : f;
}

#ifdef __CUDACC__
template<typename T>
static __device__ T gradient(int hash, T x, T y, T z)
{
    int h = hash & 15;
    T a = h < 8 ? x : y;
    T b = h < 4 ? y : (h == 12 || h == 14 ? x : z);
    return ((h & 1) ? -a : a) + ((h & 2) ? -b : b);
}

static __device__ double fade(double t)
{
    return t*t*t * (t*(t*6.0-15.0)+10.0);
}

static __device__ double blend(double weight, double a, double b)
{
    return a + weight*(b-a);
}

static __device__ float blend(float weight, float a, float b)
{
    return fmaf(weight, b-a, a);
}

template<typename T,bool zeroY>
static __device__ T perlin(const Octave &o, double x, double y, double z)
{
    x = x*o.frequency + o.x;
    z = z*o.frequency + o.z;
    int ix = (int)floor(x), iz = (int)floor(z);
    // Choose the lattice and subtract its origin in double on both paths.
    // A direct conversion of world coordinates to float loses block-scale
    // detail near the world border.
    T dx = T(x-ix), dy, dz = T(z-iz);
    const unsigned char *p = o.perm;
    int aa, ab, ba, bb;
    T fy;
    if (zeroY) {
        // Five climate fields and the X coordinate shift always sample Y=0.
        // Their two inner permutations and vertical fade are fixed per octave.
        unsigned a = o.yRows[ix&255], b = o.yRows[(ix&255)+1];
        aa = (a+iz)&255; ab = ((a>>8)+iz)&255;
        ba = (b+iz)&255; bb = ((b>>8)+iz)&255;
        dy = T(o.yFraction);
        fy = sizeof(T)==sizeof(float) ? T(o.yFade32) : T(o.yFade);
    } else {
        y = y*o.frequency + o.y;
        int iy = (int)floor(y);
        dy = T(y-iy);
        fy = fade(dy);
        int a = (p[ix&255]+iy)&255, b = (p[(ix&255)+1]+iy)&255;
        aa = (p[a]+iz)&255; ab = (p[a+1]+iz)&255;
        ba = (p[b]+iz)&255; bb = (p[b+1]+iz)&255;
    }
    T fx = fade(dx);
    T nearZ = blend(fy,
        blend(fx,gradient(p[aa],dx,dy,dz),gradient(p[ba],dx-1,dy,dz)),
        blend(fx,gradient(p[ab],dx,dy-1,dz),gradient(p[bb],dx-1,dy-1,dz)));
    T farZ = blend(fy,
        blend(fx,gradient(p[aa+1],dx,dy,dz-1),gradient(p[ba+1],dx-1,dy,dz-1)),
        blend(fx,gradient(p[ab+1],dx,dy-1,dz-1),gradient(p[bb+1],dx-1,dy-1,dz-1)));
    return blend(fade(dz),nearZ,farZ);
}

template<typename T,bool zeroY>
static __device__ double sample(const Seed &s, int type, double x, double y, double z)
{
    const Noise &n = s.noise[type];
    double a = 0, b = 0;
    for (int i=n.start; i<n.split; ++i)
        a += s.octaves[i].amplitude * perlin<T,zeroY>(s.octaves[i],x,y,z);
    const double f = 337.0/331.0;
    for (int i=n.split; i<n.end; ++i)
        b += s.octaves[i].amplitude * perlin<T,zeroY>(s.octaves[i],x*f,y*f,z*f);
    return (a+b)*n.amplitude;
}

template<typename T>
static __device__ void shifted(const Seed &seed,double x,double z,double &px,double &pz)
{
    px = x + 4*sample<T,true>(seed,shift,x,0,z);
    pz = z + 4*sample<T,false>(seed,shift,z,x,0);
}

template<typename T>
static __device__ Sample fields(const Seed *seed,double px,double pz)
{
    return {(float)sample<T,true>(*seed,temperature,px,0,pz), (float)sample<T,true>(*seed,humidity,px,0,pz),
        (float)sample<T,true>(*seed,continentalness,px,0,pz), (float)sample<T,true>(*seed,erosion,px,0,pz),
        (float)sample<T,true>(*seed,weirdness,px,0,pz)};
}

template<typename T>
static __device__ Sample climateAt(const Seed *seed,double x,double z)
{
    double px,pz;
    shifted<T>(*seed,x,z,px,pz);
    return fields<T>(seed,px,pz);
}
#endif
}
#endif
