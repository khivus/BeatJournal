#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace beat_journal {

enum class Outcome { Cleared, Failed, Abandoned };
enum class Metric { Accuracy, ClearRate, Misses, Score };
enum class ComparisonGroup { Standard, NoFail };
enum class Sort { Newest, Oldest, BestMetric };
enum class Range { Last10, Last25, Last50, All };
enum class Column {
    Date, Accuracy, ClearRate, Misses, Previous, PersonalBest,
    Outcome, Score, MaxCombo, BadCuts, Modifiers, Duration, MissesAndBadCuts
};

struct MapKey {
    std::string levelId;
    std::string version;
    std::string characteristic;
    int difficulty = 0;

    auto operator<=>(const MapKey&) const = default;
};

struct Attempt {
    std::string id;
    MapKey map;
    std::string songName;
    std::int64_t endedAtMs = 0;
    Outcome outcome = Outcome::Failed;
    bool practice = false;
    bool standard = false;
    std::optional<std::int64_t> score;
    std::optional<std::int64_t> rawScore;
    std::optional<std::int64_t> maxScore;
    std::optional<int> maxCombo;
    std::optional<int> misses;
    std::optional<int> badCuts;
    std::optional<int> cutNotes;
    std::optional<int> totalNotes;
    std::optional<int> durationMs;
    std::string rank;
    std::optional<bool> fullCombo;
    std::optional<double> leftAccuracy;
    std::optional<double> rightAccuracy;
    std::optional<double> progress;
    std::string modifiers;

    bool operator==(const Attempt&) const = default;
};

struct Settings {
    std::vector<Column> columns{
        Column::Date, Column::Accuracy, Column::ClearRate, Column::Misses,
        Column::Previous, Column::PersonalBest
    };
    Sort sort = Sort::Newest;
    Column sortColumn = Column::Accuracy;
    Metric comparisonMetric = Metric::Accuracy;
    Metric graphMetric = Metric::Accuracy;
    Range range = Range::Last25;
    bool graphEnabled = true;
    bool showPersonalBest = true;
    bool showBestAccuracy = true;
    bool showBestClearRate = true;
    bool showTotalAttempts = true;
    bool showFailed = true;
    bool showAbandoned = true;
    bool showPractice = true;
    bool enhancedResults = true;
    bool separateNoFail = false;

    bool operator==(const Settings&) const = default;
};

struct ComparisonResult {
    std::optional<Attempt> previous;
    std::optional<Attempt> personalBest;
};

struct ComparisonValues {
    std::optional<double> previous;
    std::optional<double> personalBest;

    bool operator==(const ComparisonValues&) const = default;
};

struct Summary {
    std::size_t total = 0;
    std::size_t cleared = 0;
    std::size_t failed = 0;
    std::size_t abandoned = 0;
    std::size_t practice = 0;
    std::optional<double> averageAccuracy;
    std::optional<double> averageClearRate;
    std::optional<double> bestAccuracy;
    std::optional<double> bestClearRate;
};

struct GraphPoint {
    std::string attemptId;
    std::int64_t endedAtMs = 0;
    std::optional<double> value;
    Outcome outcome = Outcome::Failed;
    bool practice = false;
};

struct GraphData {
    std::vector<GraphPoint> points;
    std::optional<double> personalBest;
};

class Store {
public:
    explicit Store(std::filesystem::path root);

    bool append(const Attempt& attempt);
    std::vector<Attempt> load() const;
    std::vector<Attempt> load(const MapKey& map) const;
    Settings loadSettings() const;
    bool saveSettings(const Settings& settings);

private:
    std::filesystem::path root_;
};

std::optional<double> metricValue(const Attempt& attempt, Metric metric);
std::optional<ComparisonGroup> comparisonGroup(const Attempt& attempt);
ComparisonGroup latestComparisonGroup(std::span<const Attempt> attempts);
std::vector<Attempt> query(std::span<const Attempt> attempts, const MapKey& map,
                           const Settings& settings);
ComparisonResult compare(std::span<const Attempt> attempts, const Attempt& current,
                         Metric metric, bool separateNoFail = false);
std::vector<ComparisonValues> compareEach(std::span<const Attempt> attempts, Metric metric,
                                          bool separateNoFail = false);
Summary summarize(std::span<const Attempt> attempts, std::optional<ComparisonGroup> group = std::nullopt);
GraphData graph(std::span<const Attempt> attempts, const Settings& settings,
                std::optional<ComparisonGroup> group = std::nullopt);

} // namespace beat_journal
