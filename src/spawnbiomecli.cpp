#include "spawnbiomecli.h"
#include "spawnbiomes.h"
#include "cubiomes/util.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QRunnable>
#include <QTextStream>
#include <QThread>
#include <QThreadPool>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <future>
#include <memory>
#include <vector>

namespace {
bool parseSeed(const QString &text, uint64_t &seed)
{
    bool ok;
    seed = text.startsWith('-') ? uint64_t(text.toLongLong(&ok)) : text.toULongLong(&ok);
    return ok;
}

struct Options {
    int side;
    bool surface, cuda, matchesOnly;
    ClimatePrecision precision;
};

bool scanRow(uint64_t seed, const Options &opt, QByteArray &row)
{
    const int mc = MC_26_3;
    SpawnBiomeResult result;
    ClimatePrecision precision = opt.precision;
    if (opt.matchesOnly && precision == ClimatePrecision::Mixed) precision = ClimatePrecision::Exact;
    for (;;) {
        if (!scanSpawnBiomes(seed,mc,opt.side,opt.surface,opt.cuda,precision,result,opt.matchesOnly))
            return false;
        if (result.ruledOut) return true;
        int found = 0, total = 0, length = 0;
        QStringList missing, farthest;
        for (int id=0; id<256; ++id) {
            if (!isSpawnBiomeTarget(mc,id)) continue;
            ++total;
            if (result.minSide[id] == INT_MAX) {
                missing << QLatin1String(biome2str(mc,id));
            } else {
                ++found;
                length = std::max(length,result.minSide[id]);
            }
        }
        bool approximate = result.usedCuda && precision == ClimatePrecision::Mixed;
        if (opt.matchesOnly && found != total) return true;
        // A candidate found in approximate mode must also pass exact generation.
        if (found == total && approximate) {
            precision = ClimatePrecision::Exact;
            continue;
        }
        if (found == total) {
            for (int id=0; id<256; ++id)
                if (isSpawnBiomeTarget(mc,id) && result.minSide[id]/2 == length/2)
                    farthest << QLatin1String(biome2str(mc,id));
        }
        auto backend = result.usedCuda ? (result.usedCpu ? "cuda+cpu" : "cuda") : "cpu";
        // Each biome name is a registry identifier. Pipes separate names within one CSV field.
        row = QStringList{QString::number(qint64(seed)),QString::number(result.spawn.x),
            QString::number(result.spawn.z),opt.surface ? "surface" : "63",QString::number(found),
            QString::number(total),found == total ? "1" : "0",
            found == total ? QString::number(length/2) : QString(),
            found == total ? QString::number(length) : QString(),
            farthest.join('|'),missing.join('|'),backend,approximate ? "mixed" :
            (result.usedCuda && precision == ClimatePrecision::Queued ? "queued" :
             result.usedCuda && precision == ClimatePrecision::Checked ? "checked" : "exact")}.join(',').toUtf8()+'\n';
        return true;
    }
}

using ScanRow = std::pair<bool,QByteArray>;

class SeedTask : public QRunnable
{
public:
    SeedTask(uint64_t seed, const Options &opt) : scan([seed,opt]() {
        ScanRow row;
        row.first = scanRow(seed,opt,row.second);
        return row;
    }) {}

    void run() override { scan(); }
    std::packaged_task<ScanRow()> scan;
};

int fail(const QString &message)
{
    std::fprintf(stderr,"%s\n",message.toLocal8Bit().constData());
    return 1;
}
}

int runSpawnBiomeScan(QCoreApplication &app)
{
    QCommandLineParser parser;
    parser.setApplicationDescription("Scan Java 26.3 Overworld biomes in a block-exact square around spawn.");
    parser.addHelpOption();
    parser.addOptions({
        {"scan-spawn-biomes", "Scan a single seed or a seed list for all non-cave Overworld biomes."},
        {"seed", "Signed or unsigned decimal seed. Repeat for multiple seeds.", "number"},
        {"seeds", "Decimal seed list, one per line. Use - for stdin.", "file"},
        {"side", "Length in blocks of the centered square.", "blocks", "3072"},
        {"surface", "Use floor(Viewer Y~) instead of Y=63."},
        {"cuda", "Use exact CUDA when supported."},
        {"cuda-fp32", "Use mixed-precision CUDA. Recheck all-biome hits exactly."},
        {"cuda-checked", "Use FP32 interpolation and recompute uncertain biome or height boundaries in FP64."},
        {"cuda-queued", "Batch uncertain columns for FP64 recomputation on the GPU."},
        {"matches-only", "Only emit complete seeds. Use exact climate bounds and exact final decisions."},
        {"jobs", "Maximum simultaneous seeds. Automatic starts short CUDA lists serially and uses up to six workers on longer lists.", "count"},
        {"out", "Write CSV to this file (default: stdout).", "file"}
    });
    if (!parser.parse(app.arguments())) return fail(parser.errorText());
    if (parser.isSet("help")) {
        std::fputs(parser.helpText().toLocal8Bit().constData(),stdout);
        return 0;
    }
    if (!parser.positionalArguments().isEmpty()) return fail("Pass seeds with --seed or --seeds.");
    if (parser.isSet("seed") == parser.isSet("seeds")) return fail("Specify either --seed or --seeds.");
    bool ok;
    int side = parser.value("side").toInt(&ok);
    if (!ok || side < 1 || side == INT_MAX) return fail("--side must be between 1 and 2147483646.");
    bool automaticJobs = !parser.isSet("jobs");
    bool jobsOk = true;
    int jobs = automaticJobs ? std::min(6,std::max(1,QThread::idealThreadCount())) :
        parser.value("jobs").toInt(&jobsOk);
    if (!jobsOk || jobs < 1 || jobs > 256) return fail("--jobs must be between 1 and 256.");
    if (int(parser.isSet("cuda-fp32")) + parser.isSet("cuda-checked") + parser.isSet("cuda-queued") > 1)
        return fail("Choose one CUDA precision mode.");
    ClimatePrecision precision = parser.isSet("cuda-queued") ? ClimatePrecision::Queued :
        parser.isSet("cuda-checked") ? ClimatePrecision::Checked :
        parser.isSet("cuda-fp32") ? ClimatePrecision::Mixed : ClimatePrecision::Exact;
    Options opt{side,parser.isSet("surface"),parser.isSet("cuda") || precision!=ClimatePrecision::Exact,
                parser.isSet("matches-only"),precision};
    setViewerCudaEnabled(opt.cuda);

    QStringList arguments = parser.values("seed");
    auto it = arguments.constBegin();
    QFile file(parser.value("seeds"));
    bool fromFile = parser.isSet("seeds");
    if (fromFile) {
        bool opened = file.fileName() == "-" ? file.open(stdin,QIODevice::ReadOnly) : file.open(QIODevice::ReadOnly);
        if (!opened) return fail(file.errorString());
    }
    QTextStream input(&file);
    QFile console;
    QSaveFile output(parser.value("out"));
    QIODevice *dest;
    if (parser.isSet("out")) {
        if (fromFile && file.fileName() != "-" && QFileInfo(file) == QFileInfo(output.fileName()))
            return fail("The input and output must be different files.");
        if (!output.open(QIODevice::WriteOnly)) return fail(output.errorString());
        dest = &output;
    } else {
        if (!console.open(stdout,QIODevice::WriteOnly)) return fail(console.errorString());
        dest = &console;
    }
    const QByteArray header = "seed,spawn_x,spawn_z,height,found,total,all,radius,min_side,farthest,missing,backend,precision\n";
    if (dest->write(header) != header.size()) return fail(dest->errorString());
    qint64 line = 0;
    QThreadPool pool;
    pool.setMaxThreadCount(std::max(1,jobs-1));
    int processed = 0;
    try {
        for (;;) {
            std::vector<uint64_t> batch;
            // Avoid a cold thread pool for a handful of seeds. On a continuing
            // list, reuse the workers to prepare the next seeds on the CPU
            // while the shared CUDA stream is busy.
            bool singleGpu = automaticJobs && processed<jobs && opt.cuda &&
                int64_t(side)*side>=4096 && viewerCudaEnabled();
            int batchSize = singleGpu ? 1 : jobs;
            while (int(batch.size()) < batchSize) {
                QString value;
                if (fromFile) {
                    value = input.readLine();
                    if (value.isNull()) break;
                    ++line;
                    value = value.trimmed();
                    if (value.isEmpty() || value.startsWith('#')) continue;
                } else {
                    if (it == arguments.constEnd()) break;
                    value = *it++;
                }
                uint64_t seed;
                if (!parseSeed(value,seed))
                    return fail(fromFile ? QString("Invalid decimal seed on line %1.").arg(line) :
                                QString("Invalid decimal seed: %1").arg(value));
                batch.push_back(seed);
            }
            if (batch.empty()) break;
            processed = std::min(jobs,processed+int(batch.size()));
            std::vector<QByteArray> rows(batch.size());
            std::vector<std::future<ScanRow>> workers;
            for (size_t i=1; i<batch.size(); ++i) {
                std::unique_ptr<SeedTask> task(new SeedTask(batch[i],opt));
                workers.push_back(task->scan.get_future());
                pool.start(task.release());
            }
            bool done = scanRow(batch[0],opt,rows[0]);
            for (size_t i=0; i<workers.size(); ++i) {
                ScanRow row = workers[i].get();
                done &= row.first;
                rows[i+1] = std::move(row.second);
            }
            if (!done) return fail("Could not generate biomes for this batch.");
            for (const QByteArray &row : rows)
                if (dest->write(row) != row.size()) return fail(dest->errorString());
            if (dest == &console && !console.flush()) return fail(console.errorString());
        }
    } catch (const std::exception &error) {
        return fail(QString::fromLocal8Bit(error.what()));
    }
    if (fromFile && file.error() != QFileDevice::NoError) return fail(file.errorString());
    if (dest == &output && !output.commit()) return fail(output.errorString());
    return 0;
}
