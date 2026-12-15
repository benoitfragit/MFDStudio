/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Measurement of the asset surveillance on real files: the figures of the editor handbook.
 *
 * @details Not a test of behaviour: it prints measurements and fails only when it cannot run. Registered
 * with the `local` label, which the `*-ci` test presets exclude. Run it from the build tree:
 *
 *     mfd_editor_watcher_benchmark <examples folder> [file count...]
 *
 * The tree is written to a temporary folder from the JSON files of `examples/`, taken in turn, so the file
 * sizes are those of real projects. Timings are wall-clock times on the calling thread, which runs nothing
 * else meanwhile; build in Release to compare with the handbook. Byte and read counts come from the probe
 * and do not depend on the build.
 */

#include "EditorAssetWatcher.h"
#include "internal/EditorAssetSurveillance.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace
{
using editor::internal::AssetFileMetadata;
using editor::internal::AssetFileSurveillance;
using editor::internal::AssetFingerprint;
using editor::internal::AssetScanBudget;
using editor::internal::AssetScanReport;

const std::atomic<bool> kNeverInterrupted {false};
constexpr int kSteadyCycles = 40;
constexpr std::size_t kImageCount = 40U;
constexpr std::size_t kImageBytes = 1024U * 1024U;

/** @brief Production disk probe that counts its work and remembers the last file whose content it read. */
class CountingDiskProbe final : public editor::internal::AssetFileProbe
{
public:
    [[nodiscard]] AssetFileMetadata ReadMetadata(const std::filesystem::path& file) override
    {
        ++metadataReads_;
        return disk_.ReadMetadata(file);
    }

    [[nodiscard]] AssetFingerprint Fingerprint(const std::filesystem::path& file, const std::uintmax_t maxBytes) override
    {
        ++contentReads_;
        lastContentRead_ = file;
        const AssetFingerprint fingerprint = disk_.Fingerprint(file, maxBytes);
        bytesHashed_ += fingerprint.bytesHashed;
        return fingerprint;
    }

    [[nodiscard]] std::size_t ContentReads() const noexcept { return contentReads_.load(); }
    [[nodiscard]] std::uintmax_t BytesHashed() const noexcept { return bytesHashed_.load(); }
    /** @brief Read on the worker's thread only, or after it is idle. */
    [[nodiscard]] const std::filesystem::path& LastContentRead() const noexcept { return lastContentRead_; }

private:
    editor::internal::DiskAssetFileProbe disk_;
    std::atomic<std::size_t> metadataReads_ {0};
    std::atomic<std::size_t> contentReads_ {0};
    std::atomic<std::uintmax_t> bytesHashed_ {0};
    std::filesystem::path lastContentRead_;
};

/** @brief Temporary folder removed with its content on destruction. */
class ScratchFolder
{
public:
    explicit ScratchFolder(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("mfd_watcher_benchmark_" + name))
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
        std::filesystem::create_directories(path_);
    }

    ~ScratchFolder()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    ScratchFolder(const ScratchFolder&) = delete;
    ScratchFolder& operator=(const ScratchFolder&) = delete;

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/** @brief Watched files of one measured tree, with the revisions an authoring load would capture. */
struct WatchedTree
{
    std::vector<std::filesystem::path> files;
    mfd::AssetFileRevisions revisions;
    std::uintmax_t bytes = 0;
};

std::string ReadWholeFile(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void WriteWholeFile(const std::filesystem::path& file, const std::string& content)
{
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output << content;
}

std::vector<std::string> LoadExampleContents(const std::filesystem::path& examples)
{
    std::vector<std::filesystem::path> sources;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(examples))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".json")
        {
            sources.push_back(entry.path());
        }
    }
    std::sort(sources.begin(), sources.end());

    std::vector<std::string> contents;
    contents.reserve(sources.size());
    for (const std::filesystem::path& source : sources)
    {
        contents.push_back(ReadWholeFile(source));
    }

    return contents;
}

WatchedTree WriteTree(const std::filesystem::path& root, const std::vector<std::string>& contents,
                      const std::size_t count)
{
    WatchedTree tree;
    tree.files.reserve(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        const std::filesystem::path folder = root / ("d" + std::to_string(index / 100U));
        std::filesystem::create_directories(folder);
        const std::string& content = contents[index % contents.size()];
        const std::filesystem::path file = (folder / ("asset_" + std::to_string(index) + ".json")).lexically_normal();
        WriteWholeFile(file, content);
        tree.files.push_back(file);
        tree.revisions[file] = mfd::MakeAssetFileRevision(content, std::filesystem::last_write_time(file));
        tree.bytes += content.size();
    }
    tree.files = editor::internal::NormalizeWatchedFiles(std::move(tree.files));
    return tree;
}

/** @brief Rewrites @p file with one byte changed and its timestamp restored: only the content tells. */
void EditKeepingSizeAndTimestamp(const std::filesystem::path& file)
{
    const std::filesystem::file_time_type timestamp = std::filesystem::last_write_time(file);
    std::string content = ReadWholeFile(file);
    char& middle = content[content.size() / 2U];
    middle = middle == 'x' ? 'y' : 'x';
    WriteWholeFile(file, content);
    std::filesystem::last_write_time(file, timestamp);
}

double MillisecondsSince(const std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

double Median(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    return values.empty() ? 0.0 : values[values.size() / 2U];
}

std::size_t CeilDivide(const std::uintmax_t value, const std::uintmax_t divisor)
{
    return static_cast<std::size_t>((value + divisor - 1U) / divisor);
}

/** @brief Worst case of the documented guarantee, in cycles. */
std::size_t GuaranteedCycles(const std::size_t files, const std::uintmax_t bytes)
{
    const AssetScanBudget budget;
    return CeilDivide(files, budget.maxFingerprintFiles) +
           CeilDivide(bytes + editor::internal::kMaxFingerprintedAssetBytes, budget.maxFingerprintBytes) + 3U;
}

/**
 * @brief Runs one cycle, then more while a baseline is pending, as the worker does after a re-arm.
 * @return Number of those cycles that reported a change.
 */
std::size_t RunArmCycles(AssetFileSurveillance& surveillance, std::size_t& cycles)
{
    std::size_t changes = 0;
    cycles = 0;
    do
    {
        changes += surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed ? 1U : 0U;
        ++cycles;
    } while (surveillance.BaselinePending());

    return changes;
}

/** @brief Steady cycles on an unchanged tree armed as after a load. */
void MeasureSteadyCycles(const WatchedTree& tree)
{
    CountingDiskProbe probe;
    AssetFileSurveillance surveillance(probe);
    std::vector<std::filesystem::path> armed = tree.files;
    surveillance.Rearm(std::move(armed), tree.revisions);
    const AssetScanReport arm = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted);

    std::vector<double> milliseconds;
    std::vector<double> kibibytes;
    AssetScanReport steady;
    for (int cycle = 0; cycle < kSteadyCycles; ++cycle)
    {
        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        steady = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted);
        milliseconds.push_back(MillisecondsSince(start));
        kibibytes.push_back(static_cast<double>(steady.bytesFingerprinted) / 1024.0);
    }

    std::printf("%6zu files (%.2f MiB) | arm cycle: %zu metadata, %zu content reads, %.1f KiB | steady cycle: "
                "median %.3f ms of %d, max %.3f ms, %zu metadata, %zu content reads, median %.1f KiB\n",
                tree.files.size(), static_cast<double>(tree.bytes) / 1048576.0, arm.metadataReads,
                arm.filesFingerprinted, static_cast<double>(arm.bytesFingerprinted) / 1024.0, Median(milliseconds),
                kSteadyCycles, *std::max_element(milliseconds.begin(), milliseconds.end()), steady.metadataReads,
                steady.filesFingerprinted, Median(kibibytes));
}

/** @brief Cycles until an edit of the file the sweep has just passed (the worst position) is reported. */
void MeasureWorstCaseLatency(const WatchedTree& tree)
{
    CountingDiskProbe probe;
    AssetFileSurveillance surveillance(probe);
    std::vector<std::filesystem::path> armed = tree.files;
    surveillance.Rearm(std::move(armed), tree.revisions);
    const bool changedAtArm = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed;
    const std::filesystem::path edited = probe.LastContentRead();
    EditKeepingSizeAndTimestamp(edited);

    const std::size_t guarantee = GuaranteedCycles(tree.files.size(), tree.bytes);
    std::size_t cycles = 0;
    bool reported = false;
    while (!reported && cycles < 4U * guarantee)
    {
        reported = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed;
        ++cycles;
    }

    std::printf("%6zu files | same-size edit with restored timestamp, worst position: reported after %zu cycles "
                "(%s); pace ceil(N/64) = %zu; guarantee %zu cycles%s\n",
                tree.files.size(), cycles, reported ? "reported" : "NOT reported",
                CeilDivide(tree.files.size(), AssetScanBudget {}.maxFingerprintFiles), guarantee,
                changedAtArm ? " (a change was reported at arm: the tree was not idle)" : "");
}

/**
 * @brief Editor-thread cost of a re-arm after a Save, as `EditorApplication::RearmAssetWatcher` does it
 * (merge the revisions, then hand the set and a copy of the revisions over), and the worker's work before
 * the first poll.
 */
void MeasureEditorThreadRearm(const WatchedTree& tree)
{
    std::vector<double> rearmMilliseconds;
    std::vector<double> watchMilliseconds;
    std::size_t contentReads = 0;
    for (int sample = 0; sample < 5; ++sample)
    {
        auto probe = std::make_unique<CountingDiskProbe>();
        const CountingDiskProbe& counters = *probe;
        editor::EditorAssetWatcher watcher(std::move(probe), AssetScanBudget {});
        mfd::AssetFileRevisions known = tree.revisions;
        std::vector<std::filesystem::path> layout = tree.files;
        mfd::AssetFileRevisions captured {*tree.revisions.begin()};

        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        std::vector<std::filesystem::path> files =
            editor::internal::MergeWatchedAssetRevisions(known, std::move(captured), std::move(layout), false);
        const std::chrono::steady_clock::time_point handOver = std::chrono::steady_clock::now();
        watcher.Watch(std::move(files), known);
        watchMilliseconds.push_back(MillisecondsSince(handOver));
        rearmMilliseconds.push_back(MillisecondsSince(start));
        if (!watcher.WaitUntilIdle(std::chrono::minutes(5)))
        {
            std::printf("the worker did not become idle\n");
        }
        contentReads = counters.ContentReads();
    }

    std::printf("%6zu files | editor thread, re-arm after a Save: median %.3f ms of 5, of which Watch() %.3f ms | "
                "content reads before the first poll: %zu\n",
                tree.files.size(), Median(rearmMilliseconds), Median(watchMilliseconds), contentReads);
}

/** @brief Content read by one Save in a project with images, which never have a revision. */
void MeasureSaveWithImages(const std::filesystem::path& root, const WatchedTree& tree)
{
    std::vector<std::filesystem::path> files = tree.files;
    const std::string image(kImageBytes, 'i');
    for (std::size_t index = 0; index < kImageCount; ++index)
    {
        const std::filesystem::path file = (root / ("image_" + std::to_string(index) + ".png")).lexically_normal();
        WriteWholeFile(file, image);
        files.push_back(file);
    }
    files = editor::internal::NormalizeWatchedFiles(std::move(files));

    CountingDiskProbe probe;
    AssetFileSurveillance surveillance(probe);
    mfd::AssetFileRevisions known = tree.revisions;
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), known);
    std::size_t loadCycles = 0;
    const std::size_t loadChanges = RunArmCycles(surveillance, loadCycles);

    // The Save writes one JSON file, hands over its revision and keeps every other one.
    const std::filesystem::path& saved = tree.files.front();
    WriteWholeFile(saved, "{\"saved\":true}");
    known[saved] = mfd::MakeAssetFileRevision(ReadWholeFile(saved), std::filesystem::last_write_time(saved));
    const std::size_t readsBefore = probe.ContentReads();
    const std::uintmax_t bytesBefore = probe.BytesHashed();
    armed = files;
    surveillance.Rearm(std::move(armed), known);
    std::size_t saveCycles = 0;
    const std::size_t saveChanges = RunArmCycles(surveillance, saveCycles);

    std::printf("%6zu files + %zu images of %zu KiB | load: %zu cycle(s) | one Save: %zu cycle(s) before idle, "
                "%zu content reads, %.2f MiB | changes reported: %zu (expected 0)\n",
                tree.files.size(), kImageCount, kImageBytes / 1024U, loadCycles, saveCycles,
                probe.ContentReads() - readsBefore, static_cast<double>(probe.BytesHashed() - bytesBefore) / 1048576.0,
                loadChanges + saveChanges);
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <examples folder> [file count...]\n", argv[0]);
        return 2;
    }

    const std::vector<std::string> contents = LoadExampleContents(argv[1]);
    if (contents.empty())
    {
        std::fprintf(stderr, "no JSON file under %s\n", argv[1]);
        return 2;
    }

    std::vector<std::size_t> counts;
    for (int argument = 2; argument < argc; ++argument)
    {
        counts.push_back(static_cast<std::size_t>(std::stoul(argv[argument])));
    }
    if (counts.empty())
    {
        counts = {100U, 1000U, 10000U};
    }

    for (const std::size_t count : counts)
    {
        const ScratchFolder folder(std::to_string(count));
        const WatchedTree tree = WriteTree(folder.Path(), contents, count);
        MeasureSteadyCycles(tree);
        MeasureEditorThreadRearm(tree);
        MeasureWorstCaseLatency(WriteTree(folder.Path(), contents, count));
        if (count == counts.front())
        {
            MeasureSaveWithImages(folder.Path(), WriteTree(folder.Path(), contents, count));
        }
    }

    return 0;
}
