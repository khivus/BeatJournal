#include "History.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {

using namespace beat_journal;
namespace fs = std::filesystem;

const MapKey baseMap{"custom_level_SHA1", "sha1:10a6a063", "Standard", 7};

void check(bool condition, std::string_view description) {
    if (!condition)
        throw std::runtime_error(std::string(description));
}

bool near(std::optional<double> value, double expected) {
    return value && std::abs(*value - expected) < 0.0001;
}

Attempt makeAttempt(std::string id, std::int64_t timestamp, std::int64_t rawScore,
                    int cutNotes, int misses) {
    Attempt result;
    result.id = std::move(id);
    result.map = baseMap;
    result.songName = "Song with tab\tand line\nbreak";
    result.endedAtMs = timestamp;
    result.outcome = Outcome::Cleared;
    result.standard = true;
    result.score = rawScore + 1;
    result.rawScore = rawScore;
    result.maxScore = 1000;
    result.maxCombo = 12;
    result.misses = misses;
    result.badCuts = 1;
    result.cutNotes = cutNotes;
    result.totalNotes = 100;
    result.durationMs = 16000;
    result.rank = "S";
    result.fullCombo = false;
    result.leftAccuracy = 87.61341;
    result.rightAccuracy = 88.25;
    result.progress = 100;
    result.modifiers = "No Arrows\\test";
    return result;
}

struct TestDirectory {
    explicit TestDirectory(const fs::path& parent) {
        const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = parent / ("beat-journal-tests-" + std::to_string(timestamp));
        check(fs::create_directory(path), "Create isolated test directory");
    }

    ~TestDirectory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }

    fs::path path;
};

void testPersistence(const fs::path& root) {
    Store store(root);
    check(store.load().empty() && store.load(baseMap).empty(), "Empty history");
    check(store.loadSettings() == Settings{}, "Default settings");

    const auto cleared = makeAttempt("clear/tab\t", 10, 865, 90, 9);
    auto failed = makeAttempt("fail", 20, 125, 30, 4);
    failed.outcome = Outcome::Failed;
    failed.progress = 31.5;
    failed.rank.clear();
    auto abandoned = makeAttempt("quit", 30, 330, 51, 5);
    abandoned.outcome = Outcome::Abandoned;
    abandoned.badCuts.reset();
    abandoned.rightAccuracy.reset();
    auto practice = makeAttempt("practice", 40, 990, 93, 8);
    practice.practice = true;
    practice.standard = false;
    practice.fullCombo.reset();
    auto changedVersion = makeAttempt("changed-version", 50, 910, 95, 2);
    changedVersion.map.version = "sha1:changed";
    auto changedCharacteristic = makeAttempt("changed-mode", 60, 910, 95, 2);
    changedCharacteristic.map.characteristic = "OneSaber";
    auto changedDifficulty = makeAttempt("changed-difficulty", 70, 910, 95, 2);
    changedDifficulty.map.difficulty = 5;

    for (const auto& item : {changedDifficulty, abandoned, practice, cleared, changedVersion,
                             failed, changedCharacteristic})
        check(store.append(item), "Append attempt");
    check(store.append(cleared), "Re-appending a record is idempotent");
    auto conflict = cleared;
    conflict.score = 0;
    check(!store.append(conflict), "Reject a different attempt with the same ID in the same map");
    auto badRecord = cleared;
    badRecord.id = "missing-version";
    badRecord.map.version.clear();
    check(!store.append(badRecord), "Reject incomplete map identity");
    badRecord = cleared;
    badRecord.id = "bad-accuracy";
    badRecord.leftAccuracy = std::numeric_limits<double>::infinity();
    check(!store.append(badRecord), "Reject non-finite percentage");

    const Store reopened(root);
    check(reopened.load(baseMap) == std::vector{cleared, failed, abandoned, practice},
          "Persist all attempt types and preserve optional values and escaped strings");
    check(reopened.load().size() == 7, "Load all map partitions");
    check(reopened.load(changedVersion.map) == std::vector{changedVersion}, "Isolate revisions");
    check(reopened.load(changedCharacteristic.map) == std::vector{changedCharacteristic},
          "Isolate characteristics");
    check(reopened.load(changedDifficulty.map) == std::vector{changedDifficulty},
          "Isolate difficulties");

    for (const auto& entry : fs::recursive_directory_iterator(root / "attempts")) {
        if (entry.path().filename() != "6661696c.tsv")
            continue;
        std::ofstream(entry.path(), std::ios::trunc) << "torn attempt";
        fs::copy_file(entry.path().parent_path() / "71756974.tsv",
                      entry.path().parent_path() / "copied.tsv");
        fs::copy_file(entry.path().parent_path() / "71756974.tsv",
                      entry.path().parent_path() / "unfinished.tsv.tmp");
        const auto practicePath = entry.path().parent_path() / "7072616374696365.tsv";
        std::ifstream modern(practicePath, std::ios::binary);
        std::string oldHeader;
        std::string fields;
        std::string row;
        std::getline(modern, oldHeader);
        std::getline(modern, fields);
        std::getline(modern, row);
        modern.close();
        check(oldHeader == "beat-journal-attempt-v2", "New attempts use the checksummed format");
        std::ofstream(practicePath, std::ios::binary | std::ios::trunc)
            << "beat-journal-attempt-v1\n" << fields << '\n' << row << '\n';
        break;
    }
    check(reopened.load(baseMap) == std::vector{cleared, abandoned, practice},
          "Skip corrupt, mismatched duplicate and unfinished files independently");
    check(!store.append(failed), "Preserve an unreadable existing record for recovery");
    auto next = makeAttempt("next", 80, 800, 90, 5);
    check(store.append(next), "Corruption does not block new appends");
    check(reopened.load(baseMap).back() == next, "New attempt survives corrupt predecessor");
}

void testSettings(const fs::path& root) {
    Store store(root);
    Settings settings;
    settings.columns = {Column::Misses, Column::Accuracy, Column::Date, Column::Modifiers};
    settings.sort = Sort::BestMetric;
    settings.sortColumn = Column::Misses;
    settings.comparisonMetric = Metric::Score;
    settings.graphMetric = Metric::ClearRate;
    settings.range = Range::Last50;
    settings.graphEnabled = false;
    settings.showPersonalBest = false;
    settings.showBestAccuracy = false;
    settings.showBestClearRate = false;
    settings.showTotalAttempts = false;
    settings.showFailed = false;
    settings.showAbandoned = false;
    settings.showPractice = false;
    settings.enhancedResults = false;
    settings.separateNoFail = true;
    check(store.saveSettings(settings), "Save all settings");
    check(store.loadSettings() == settings, "Retrieve toggles, ordering, and independent metrics");

    const auto settingsPath = root / "settings.tsv";
    std::ifstream modern(settingsPath, std::ios::binary);
    std::string header;
    std::string fields;
    std::string row;
    std::string checksum;
    std::getline(modern, header);
    std::getline(modern, fields);
    std::getline(modern, row);
    std::getline(modern, checksum);
    modern.close();
    const auto altered = "newest" + row.substr(row.find('\t'));
    std::ofstream(settingsPath, std::ios::binary | std::ios::trunc)
        << header << '\n' << fields << '\n' << altered << '\n' << checksum << '\n';
    check(store.loadSettings() == Settings{}, "Reject valid-looking values after checksum changes");
    const auto previousFields = fields.substr(0, fields.rfind('\t'));
    const auto previousRow = row.substr(0, row.rfind('\t'));
    auto previousSettings = settings;
    previousSettings.separateNoFail = false;
    std::ofstream(settingsPath, std::ios::binary | std::ios::trunc)
        << "beat-journal-settings-v1\n" << previousFields << '\n' << previousRow << '\n';
    check(store.loadSettings() == previousSettings, "Read settings v1 with No Fail separation off");
    std::ofstream(settingsPath, std::ios::binary | std::ios::trunc)
        << "beat-journal-settings-v2\n" << previousFields << '\n' << previousRow << "\n84d6e9d6f02e0ffd\n";
    check(store.loadSettings() == previousSettings, "Read settings v2 with No Fail separation off");
    check(store.saveSettings(settings), "Write the new No Fail setting after upgrading");

    auto invalid = settings;
    invalid.columns.push_back(Column::Date);
    check(!store.saveSettings(invalid), "Reject repeated columns");
    check(store.loadSettings() == settings, "Rejected settings leave valid settings in place");
    std::ofstream(root / "settings.tsv", std::ios::trunc) << "invalid";
    check(store.loadSettings() == Settings{}, "Corrupt settings fall back to defaults");
    check(store.saveSettings(settings), "Valid settings can replace a corrupt file");
    check(store.loadSettings() == settings, "Re-read recovered settings");
    settings.columns = {Column::Date, Column::MissesAndBadCuts, Column::Accuracy};
    check(store.saveSettings(settings) && store.loadSettings() == settings,
          "Persist the combined errors column and its position");
}

void testConcurrentAppend(const fs::path& root) {
    const auto shared = makeAttempt("same", 10, 865, 90, 9);
    std::array<std::future<bool>, 5> writers;
    for (std::size_t index = 0; index < writers.size(); ++index) {
        writers[index] = std::async(std::launch::async, [&, index] {
            Store store(root);
            const auto own = makeAttempt(std::to_string(index),
                                         static_cast<std::int64_t>(index + 20), 860, 91, 8);
            return store.append(shared) && store.append(own);
        });
    }
    for (auto& writer : writers)
        check(writer.get(), "Concurrent in-process writers complete");
    check(Store(root).load(baseMap).size() == writers.size() + 1,
          "Concurrent duplicates remain a single record");
}

void testMetricsAndComparison() {
    const auto first = makeAttempt("first", 10, 970, 80, 9);
    const auto previous = makeAttempt("previous", 20, 890, 91, 2);
    const auto current = makeAttempt("current", 50, 930, 92, 3);
    const auto future = makeAttempt("future", 90, 990, 99, 0);
    auto failed = makeAttempt("failed", 25, 980, 97, 1);
    failed.outcome = Outcome::Failed;
    auto abandoned = makeAttempt("abandoned", 30, 980, 97, 1);
    abandoned.outcome = Outcome::Abandoned;
    auto practice = makeAttempt("practice", 40, 990, 98, 1);
    practice.practice = true;
    auto incompatible = makeAttempt("modifiers", 41, 995, 99, 0);
    incompatible.standard = false;
    auto differentMap = makeAttempt("other", 45, 997, 100, 0);
    differentMap.map.version = "different";
    const std::vector attempts{future, failed, current, previous, incompatible,
                               first, differentMap, abandoned, practice};

    check(near(metricValue(current, Metric::Accuracy), 93), "Accuracy uses unmodified score");
    check(near(metricValue(current, Metric::ClearRate), 92), "Clear rate uses cut notes");
    check(near(metricValue(failed, Metric::Accuracy), 98), "Metrics survive failed attempts");

    const auto accuracy = compare(attempts, current, Metric::Accuracy);
    check(accuracy.previous == previous && accuracy.personalBest == first,
          "Find previous and pre-existing PB by chronology and compatible map");
    const auto misses = compare(attempts, current, Metric::Misses);
    check(misses.previous == previous && misses.personalBest == previous, "Fewer misses are better");
    check(!compare(attempts, failed, Metric::Accuracy).personalBest,
          "Failed attempts are excluded from standard PB");
    check(!compare(attempts, practice, Metric::Accuracy).personalBest,
          "Practice attempts are excluded from standard PB");
    const auto values = compareEach(attempts, Metric::Accuracy);
    for (std::size_t index = 0; index < attempts.size(); ++index) {
        const auto comparison = compare(attempts, attempts[index], Metric::Accuracy);
        check(values[index].previous == (comparison.previous
                  ? metricValue(*comparison.previous, Metric::Accuracy) : std::nullopt),
              "Batch previous values agree with individual comparisons");
        check(values[index].personalBest == (comparison.personalBest
                  ? metricValue(*comparison.personalBest, Metric::Accuracy) : std::nullopt),
              "Batch PB values agree with individual comparisons");
    }

    auto unknown = current;
    unknown.maxScore = 0;
    unknown.totalNotes.reset();
    check(!metricValue(unknown, Metric::Accuracy) && !metricValue(unknown, Metric::ClearRate),
          "Unsupported or empty denominators have no percentage");
    unknown.maxScore = 1;
    check(!metricValue(unknown, Metric::Accuracy), "Invalid percentages have no value");

    const auto sameMap = query(attempts, baseMap, {});
    const auto summary = summarize(sameMap);
    check(summary.total == 8 && summary.cleared == 6 && summary.failed == 1
              && summary.abandoned == 1 && summary.practice == 1,
          "Summarize attempts by outcome");
    check(near(summary.bestAccuracy, 99) && near(summary.bestClearRate, 99)
              && near(summary.averageClearRate, 90.5),
          "Summarize accuracy and note clear rate independently across standard clears");

    Settings settings;
    settings.showFailed = false;
    settings.showAbandoned = false;
    settings.showPractice = false;
    check(query(attempts, baseMap, settings)
              == std::vector{future, current, incompatible, previous, first},
          "Hide each attempt type and default to newest");
    settings.sort = Sort::Oldest;
    check(query(attempts, baseMap, settings)
              == std::vector{first, previous, incompatible, current, future},
          "Sort oldest first");
    settings.sort = Sort::BestMetric;
    settings.sortColumn = Column::Misses;
    check(query(attempts, baseMap, settings)
              == std::vector{future, incompatible, previous, current, first},
          "Sort ascending by misses, newest wins ties");
}

void testGraph() {
    std::vector<Attempt> attempts;
    for (int index = 35; index > 0; --index) {
        attempts.push_back(makeAttempt(std::to_string(index), index, 800, 50 + index, index));
    }
    auto practice = makeAttempt("practice", 36, 1000, 100, 0);
    practice.practice = true;
    auto failed = makeAttempt("failed", 37, 1000, 100, 0);
    failed.outcome = Outcome::Failed;
    attempts.push_back(practice);
    attempts.push_back(failed);

    Settings settings;
    settings.graphMetric = Metric::Misses;
    settings.range = Range::Last10;
    auto data = graph(attempts, settings);
    check(data.points.size() == 10 && data.points.front().attemptId == "26"
              && data.points.back().attemptId == "35",
          "Chronological graph selects the newest comparable samples only");
    check(near(data.personalBest, 1), "Historical PB spans beyond plotted range");
    settings.range = Range::Last25;
    check(graph(attempts, settings).points.size() == 25, "Last 25 graph");
    settings.range = Range::Last50;
    check(graph(attempts, settings).points.size() == 35, "Range handles fewer than 50 samples");
    settings.range = Range::All;
    settings.graphMetric = Metric::ClearRate;
    data = graph(attempts, settings);
    check(near(data.points.front().value, 51) && near(data.personalBest, 85),
          "Graph supports clear rate and lower-than-100 PB");
    settings.showPersonalBest = false;
    check(!graph(attempts, settings).personalBest, "Hide graph PB line");
    settings.graphEnabled = false;
    check(graph(attempts, settings).points.empty(), "Disable graph");
}

void testNoFailComparisons(const fs::path& root) {
    auto first = makeAttempt("first-no-fail", 10, 123309, 205, 4);
    first.standard = false;
    first.modifiers = "No Fail";
    first.maxScore = 192395;
    first.totalNotes = 217;
    auto second = first;
    second.id = "penalized-no-fail";
    second.endedAtMs = 20;
    second.score = 65191;
    second.rawScore = 130383;
    second.cutNotes = 196;
    auto third = second;
    third.id = "new-no-fail-best";
    third.endedAtMs = 40;
    third.score = 181931;
    third.rawScore = 181931;
    third.cutNotes = 216;
    auto standard = makeAttempt("standard", 30, 999, 100, 0);
    auto differentModifiers = third;
    differentModifiers.id = "faster-no-fail";
    differentModifiers.endedAtMs = 50;
    differentModifiers.modifiers = "No Fail, Faster Song";
    auto practice = third;
    practice.id = "practice";
    practice.endedAtMs = 60;
    practice.practice = true;

    Store store(root);
    for (const auto& attempt : {first, second, standard, third, differentModifiers, practice}) {
        check(store.append(attempt), "Save historical attempts with mixed modifiers");
    }
    const auto attempts = store.load(baseMap);
    check(latestComparisonGroup(attempts) == ComparisonGroup::NoFail,
          "Use the latest comparable category even when older categories exist");
    const auto NoFailAccuracy = compare(attempts, third, Metric::Accuracy, true);
    check(NoFailAccuracy.previous == second && NoFailAccuracy.personalBest == second,
          "Compare a No Fail clear against the previous No Fail clear using raw accuracy");
    check(compare(attempts, third, Metric::Score, true).personalBest == first,
          "Score personal best uses the game score after the No Fail penalty");
    check(!compare(attempts, standard, Metric::Accuracy, true).personalBest,
          "Standard history stays independent of No Fail");
    check(compareEach(attempts, Metric::Accuracy, true)[3].previous == metricValue(second, Metric::Accuracy),
          "Batch comparisons keep the same category separation");
    const auto mixed = compare(attempts, third, Metric::Accuracy);
    check(mixed.previous == standard && mixed.personalBest == standard,
          "Standard and No Fail clears share their baseline by default");
    check(compareEach(attempts, Metric::Accuracy)[3].previous == metricValue(standard, Metric::Accuracy),
          "Batch comparisons mix No Fail and regular clears by default");
    const auto summary = summarize(attempts, ComparisonGroup::NoFail);
    check(summary.total == 6 && near(summary.bestAccuracy, 100.0 * 181931 / 192395)
              && near(summary.bestClearRate, 100.0 * 216 / 217),
          "Recover No Fail bests without changing saved history records");
    Settings separated;
    separated.separateNoFail = true;
    const auto progression = graph(attempts, separated);
    check(progression.points.size() == 3 && progression.points.front().attemptId == first.id
              && progression.points.back().attemptId == third.id
              && progression.personalBest == metricValue(third, Metric::Accuracy),
          "Plot every compatible No Fail clear in order");
    check(graph(attempts, separated, ComparisonGroup::Standard).points.size() == 1,
          "Switch the graph to the independent standard category");
    check(graph(attempts, {}).points.size() == 4 && near(summarize(attempts).bestAccuracy, 99.9),
          "The graph and bests include standard and No Fail clears by default");
}

} // namespace

int main(int argc, char** argv) try {
    const TestDirectory directory(argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path());
    testPersistence(directory.path / "attempt-store");
    testSettings(directory.path / "settings-store");
    testConcurrentAppend(directory.path / "concurrent-store");
    testMetricsAndComparison();
    testGraph();
    testNoFailComparisons(directory.path / "no-fail-store");
    std::cout << "Beat Journal history tests passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
