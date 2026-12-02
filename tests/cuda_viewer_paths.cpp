// Link against the viewer's release objects except main.o. Test the same map
// workers that paint the GUI and generate session conditions for headless tests.
#include "src/world.h"
#include "src/mainwindow.h"
#include "src/util.h"
#include "src/viewercuda.h"
#include "cubiomes/util.h"
#include <QCoreApplication>
#include <QApplication>
#include <QMenu>
#include <QTranslator>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" int getStructureConfig_override(int type,int mc,StructureConfig *sc)
{
    return getStructureConfig_default(type,mc,sc);
}

static void require(bool value,const char *label)
{
    if (!value) { std::fprintf(stderr,"Failed: %s\n",label); std::exit(1); }
}

static void mapTiles()
{
    std::atomic_bool stopped{false};
    Level level;
    level.isdel = &stopped;
    level.lopt.mode = LOPT_BIOMES;
    level.dim = DIM_OVERWORLD;
    level.pixs = 129;
    uint64_t blocks = 0;
    for (int mc : {MC_1_18,MC_1_19_2,MC_1_19_4,MC_1_20_6,MC_1_21_4,MC_1_21_5,MC_26_2,MC_26_3}) {
        for (bool large : {false,true}) {
            level.wi.mc = mc;
            level.wi.large = large;
            level.wi.seed = UINT64_C(0xfedcba9876543210);
            setupGenerator(&level.g,mc,large ? LARGE_BIOMES : 0);
            applySeed(&level.g,DIM_OVERWORLD,level.wi.seed);
            for (int scale : {1,4}) {
                level.scale = scale;
                level.blocks = level.pixs*scale;
                for (int height : {-63,63,319}) {
                    level.wi.y = height;
                    int tileX = 29998000/level.blocks, tileZ = -73;
                    setViewerCudaEnabled(false);
                    Quad cpu(&level,tileX,tileZ);
                    cpu.run();
                    setViewerCudaEnabled(true);
                    Quad gpu(&level,tileX,tileZ);
                    gpu.run();
                    require(cpu.img && gpu.img,"map image");
                    require(std::equal(cpu.biomes,cpu.biomes+level.pixs*level.pixs,gpu.biomes),"map IDs");
                    require(*cpu.img == *gpu.img,"painted map");
                    require(std::strcmp(viewerCudaStatus(),"active")==0,"map CUDA dispatch");
                    blocks += level.pixs*level.pixs;
                }
            }
        }
    }
    std::printf("GUI map matched at %llu pixels (8 versions, 1:1/1:4, normal/large, 3 heights)\n",
                (unsigned long long)blocks);
}

static void structures()
{
    WorldInfo wi;
    wi.mc = MC_26_3;
    wi.seed = UINT64_C(0xabcd1234f00d);
    wi.large = false;
    for (int type : {Treasure,Village,Monument}) {
        StructureConfig sc;
        require(getStructureConfig_override(type,wi.mc,&sc),"structure config");
        for (bool candidates : {false,true}) {
            // The larger candidate rectangle crosses the 65,536-region batch boundary.
            int span = sc.regionSize*16;
            int x0 = -37*span-13, z0 = -45*span+1;
            int x1 = x0+span*(candidates ? 281 : 69)+11;
            int z1 = z0+span*(candidates ? 239 : 63)-7;
            std::vector<VarPos> reference,trial;
            setViewerCudaEnabled(false);
            getStructs(&reference,sc,wi,DIM_OVERWORLD,x0,z0,x1,z1,candidates);
            setViewerCudaEnabled(true);
            getStructs(&trial,sc,wi,DIM_OVERWORLD,x0,z0,x1,z1,candidates);
            require(std::strcmp(viewerCudaStatus(),"active")==0,"structure CUDA dispatch");
            require(!reference.empty() && reference.size()==trial.size(),"structure count");
            for (size_t i=0;i<reference.size();++i)
                require(reference[i].p.x==trial[i].p.x && reference[i].p.z==trial[i].p.z &&
                    (candidates || reference[i].detail()==trial[i].detail()),"structure position / variant");
            std::printf("structure=%d candidates=%d matched %zu positions\n",type,candidates,trial.size());
        }
    }
}

static void interleavedSeedListAndMap()
{
    Generator g;
    setupGenerator(&g,MC_26_3,0);
    applySeed(&g,DIM_OVERWORLD,3);
    Range r{1,-125,91,129,131,63,1};
    std::vector<int> expected(getMinCacheSize(&g,1,r.sx,1,r.sz)),actual(expected.size());
    require(genBiomes(&g,expected.data(),r)==0,"reference tile");
    require(cudaOverworldBiomeTile(g,r,actual.data(),ClimatePrecision::Checked),"prepare biome model");
    StructureConfig sc;
    require(getStructureConfig_default(Village,MC_1_12,&sc),"list placement config");
    std::vector<uint64_t> seeds(8193);
    for (size_t i=0;i<seeds.size();++i) seeds[i]=UINT64_C(0xa331d7813b)+i;
    std::vector<unsigned char> mask(seeds.size());
    require(cudaStructureSeedMask(seeds.data(),int(seeds.size()),sc,-145,-145,145,145,1,mask.data()),
            "structure list upload");
    require(cudaOverworldBiomeTile(g,r,actual.data(),ClimatePrecision::Checked),"restore biome model");
    require(std::equal(expected.begin(),expected.begin()+r.sx*r.sz,actual.begin()),"map after seed list");
    std::puts("A map tile matched after an interleaved 8193-seed structure upload.");
}

int main(int argc,char **argv)
{
    if (argc==2 && !std::strcmp(argv[1],"--menu")) {
        QApplication app(argc,argv);
        QTranslator translator;
        require(translator.load(":/lang/zh_CN.qm"),"Chinese resource");
        app.installTranslator(&translator);
        setViewerCudaEnabled(true);
        setViewerMapPrecision(ClimatePrecision::Checked);
        QMenu edit;
        int refreshes=0;
        MainWindow::addCudaScanMenu(&edit,[&]{++refreshes;});
        QMenu *menu=edit.actions().last()->menu();
        require(menu && menu->title()==QStringLiteral("主世界群系计算精度"),"precision submenu");
        const auto modes=menu->actions();
        require(modes.size()==4 && modes[2]->isChecked(),"initial checked mode");
        for (int i : {1,0,2,3}) {
            modes[i]->trigger();
            require(modes[i]->isChecked() && viewerMapPrecision()==ClimatePrecision(i),"precision action");
        }
        edit.actions().first()->trigger();
        require(!menu->isEnabled() && !viewerCudaEnabled(),"CUDA disabled");
        edit.actions().first()->trigger();
        require(menu->isEnabled() && viewerCudaEnabled() && refreshes==6,"CUDA enabled and map refreshed");
        std::puts("Translated GUI menu selected all four modes and refreshed the map on each change.");
        return 0;
    }
    QCoreApplication app(argc,argv);
    setStructureConfigProvider(getStructureConfig_override);
    if (argc==2 && !std::strcmp(argv[1],"--conditions")) {
        Condition c{};
        c.version = Condition::VER_CURRENT;
        c.save=1; c.type=F_VILLAGE; c.count=1; c.rmax=145;
        std::printf("village %s\n",c.toHex().toLatin1().constData());
        c.type=F_BIOME; c.rmax=0; c.step=1; c.y=63;
        c.x1=-137; c.z1=-129; c.x2=141; c.z2=132;
        c.biomeToFind = UINT64_C(1)<<plains;
        std::printf("biome1 %s\n",c.toHex().toLatin1().constData());
        c.step=4;
        c.biomeToExcl = UINT64_C(1)<<desert;
        std::printf("biome4 %s\n",c.toHex().toLatin1().constData());
        return 0;
    }
    initBiomeColors(g_biomeColors);
    mapTiles();
    structures();
    interleavedSeedListAndMap();
}
