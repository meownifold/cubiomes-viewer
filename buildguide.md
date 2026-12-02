# Cubiomes Viewer Build Instructions

Cubiomes Viewer is a Qt5 application and requires:
* Qt5.9 or newer
* GNU C++ compiler (GCC or Clang).

The cubiomes generator and the standalone profile and CUDA components are pinned
as submodules. The Qt build compiles the CUDA host sources against the same
cubiomes objects as the viewer, including its structure configuration callbacks.


## The Compiler

You should have either GCC or Clang installed.

Windows users can use MinGW, which can be installed together with Qt, using the Qt Installer.


## Get Qt5

Depending on your operating system you may have several options for installing Qt5,
but [Using the Qt Installer](buildguide.md#using-the-qt-installer) should be the most general method.
Many Linux distros already provide Qt in their repositories and you can also
[Get Qt With Your Package Manager](buildguide.md#get-qt-with-your-package-manager) instead if you wish.

For a static build you will have to [Compile Qt from Source](buildguide.md#compile-qt-from-source).


### Using the Qt Installer

You can use the [Qt Online Installer](https://www.qt.io/download-qt-installer) if you have a Qt account or don't mind creating one.
It is also possible to use the [Qt Offline Installer](https://www.qt.io/offline-installers) without an account,
but you have to disconnect from the internet when you launch the installer, otherwise it will require a Qt account again, which is a little irritating.

Choose an installation path without spaces.

The only required component is the Qt5 base install for your compiler.
(Make sure to select a compiler which supports GNU extensions, such as MinGW.)

I would also recommend installing QtCreator, as well as MinGW on Windows from the Developer Tools.


### Get Qt With Your Package Manager

##### Debian
```
$ sudo apt install build-essential qt5-default
```
##### Fedora
```
$ sudo dnf install qt5-qtbase-devel qt5-linguist
```
##### macOS
```
$ xcode-select --install
$ brew install qt@5
$ brew link qt@5
```

### Compile Qt from Source

You can get the Qt sources from the [Qt download archive](https://download.qt.io/archive/qt).
For cubiomes-viewer it is sufficient to get the qtbase submodule.

Check the system requirements on the [Qt Wiki](https://wiki.qt.io/Building_Qt_5_from_Git),
which will depend on the platform and Qt version.

A possible configuration for a static build may be:
```
$ mkdir qt5; cd qt5
$ wget https://download.qt.io/archive/qt/5.15/5.15.12/submodules/qtbase-everywhere-opensource-src-5.15.12.tar.xz
$ tar xf qtbase-everywhere-opensource-src-5.15.12.tar.xz
$ ./qtbase-everywhere-src-5.15.12/configure -release -static -opensource -confirm-license -nomake examples -opengl -fontconfig -system-freetype -qt-zlib -qt-libjpeg -qt-libpng -qt-pcre -qt-harfbuzz -prefix .
$ make -s -j 4
```

## Get the Cubiomes Sources

The cubiomes-viewer repository includes the cubiomes library as a submodule and requires a recursive clone:
```
$ git clone --recurse-submodules --branch codex/cuda-and-cpu-profiles https://github.com/meownifold/cubiomes-viewer.git
```
If you have QtCreator you can now just open the `cubiome-viewer.pro` file and configure the project.

Alternatively you can manually prepare a build directory:
```
$ cd cubiomes-viewer
$ mkdir build
$ cd build
```
and build cubiomes-viewer:
```
$ qmake ..
$ make
```

#### Notes:

With some Qt installs it is `qmake-qt5` instead.
With MinGW the make command is something like `minwgw32-make` instead.
If the commands are not found, make sure that the Qt `bin` directory is in the `PATH` variable.
(The same applies to `C:/Qt/Qt15.12.12/Tools/mingw730_64/bin` or wherever your compiler is installed.)

### Optional CUDA acceleration on Windows or Linux

The viewer can load a CUDA kernel module named `viewer-scan.ptx` from the
directory containing its executable. To build that module together with the
viewer, put the CUDA Toolkit's `nvcc` on your build PATH and run the following
in a fresh build directory inside the repository.

```sh
qmake ../cubiomes-viewer.pro CONFIG+=release CONFIG+=with_cuda
make
```

Use `mingw32-make` for a MinGW Qt kit. The Qt compiler builds the viewer,
and `nvcc` compiles the CUDA kernels. On Windows, use a shell with a
host compiler supported by your CUDA Toolkit on PATH for the `nvcc` step.
The build runs on the CPU. To distribute the CUDA build, keep
`viewer-scan.ptx` beside the executable and include the usual Qt runtime files.

The default PTX target is `compute_75`. Select a different target supported by
your toolkit by adding `CUDA_ARCH=compute_86`, for example, to the qmake command.
Add `CUDA_SM=86` to also build `viewer-scan-sm86.cubin` for an RTX 3090.
Ship this file beside the PTX to avoid driver JIT compilation on matching GPUs.
At run time the NVIDIA driver must support the module's PTX version and the GPU
must support its target architecture. A driver or module failure falls back to
the ordinary CPU path.

To add the module to a viewer built from this source tree, you can also run
the following from the repository root and copy the result next to the viewer.
Keep multiply and add separate to reproduce cubiomes' noise and spline calculations.

```sh
nvcc --ptx --std=c++14 --fmad=false --gpu-architecture=compute_75 components/cubiomes-cuda/src/viewer_scan.cu -o viewer-scan.ptx
```

Launch the viewer with `--cuda` to opt in, or check **Edit → Use CUDA for scans**
in the GUI. An ordinary launch uses the CPU.

Large structure scans can batch candidate placements across 4,096 or more
placement regions. The CPU checks biome and terrain viability. Full-area biome
scans can use CUDA for ordinary Overworld biomes at 1:1 and 1:4 from Minecraft 1.18, or in the End
at 1:4 and 1:16 from 1.9. Locate Biome and random biome sampling use the CPU.
For ordinary Overworld biomes the GPU samples the two coordinate shifts and
five climate fields once per horizontal quart cell. It evaluates the depth
spline, searches the selected Minecraft version's biome tree, and resolves
the resulting biome at each block. The tree stays on the GPU across tiles.
For a 64-bit seed list with at least 1,024 entries remaining, a selective,
positive structure condition relative to the world origin can reject seeds
before the CPU evaluates the complete condition tree. The condition must cover
at most 64 placement regions and use a supported structure.

#### Overworld precision

Select a mode under **Edit → Overworld biome precision**, or start the viewer
with one of the following switches. The spawn-biome scanner accepts them too.

| Switch | How a column is evaluated |
| --- | --- |
| `--cuda` | Uses cubiomes' original precision for noise, splines and biome decisions. |
| `--cuda-fp32` | Uses FP32 for lattice-local noise interpolation, including the two coordinate-shift noises. Biome boundaries can move. |
| `--cuda-checked` | Uses exact coordinate shifts and integer lattice indices, then FP32 interpolation within each cell. It propagates noise error bounds through the spline and biome classification, and recomputes columns in the original precision when the height or winning biome could change. |
| `--cuda-queued` | Applies the same boundary checks. Each fixed-height tile uses one GPU refinement batch. Surface tiles first refine uncertain heights, then use the resolved neighboring heights to collect and refine uncertain biome assignments. |

Saved seed-search conditions for modern Overworld biomes can also use
`--cuda-checked` or `--cuda-queued`. With approximate map precision selected, these conditions
continue to use the original precision for seed inclusion and exclusion.

#### Scan the square around spawn

For one seed use `--seed 3`. For a list, supply one signed or unsigned 64-bit
seed per line. The command below searches sea level (Y=63) on the default
Minecraft version and writes one result per seed in input order.

```sh
cubiomes-viewer --scan-spawn-biomes --seeds seeds.txt --side 3072 --cuda-checked --out sea.csv
cubiomes-viewer --scan-spawn-biomes --seeds seeds.txt --side 3072 --surface --cuda-checked --matches-only --out matches.csv
```

`--surface` uses the viewer's hover estimate `Y~` for each 4×4 column. Both
modes look for the same non-cave Overworld biomes, including oceans and
excluding sulfur caves. For width 3072 the spawn-relative offsets on each
axis run from −1536 through +1535. When every target is present, `radius`
is the largest of the per-biome nearest Chebyshev distances, and `min_side`
is the smallest centered width under the same convention, including odd
widths. On a miss these two fields are empty and `missing` lists the biomes.

By default, a single worker feeds a short CUDA list while the GPU scans many
columns in parallel. A continuing list reuses up to six workers to prepare
seeds on the CPU while the GPU is busy. CPU-only scanning uses up to six
workers from the start. An explicit `--jobs N` sets the number of simultaneous
seeds on either backend.

`--matches-only` writes just the hits. CUDA can rule out a seed when its exact
temperature and continentalness cannot produce a required biome anywhere in
the square. Remaining seeds are checked with the selected exact or boundary-checked
path. When using FP32 alone, positive hits are verified in full precision.
With `--matches-only --cuda-fp32` all decisions use full precision.

The standalone `bench_spawn_biomes` uses the fixed seeds 0 through 5. Use
`--compare-precision --parallel` to rotate the order of the three CUDA modes,
and add `--surface` for estimated height. Use `--verify --checked` to compare
every biome ID with the CPU. Adding `--surface` also compares every estimated Y.

