#include "History.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <mutex>
#include <numeric>
#include <sstream>
#include <string_view>
#include <tuple>
#include <type_traits>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace beat_journal {
namespace {

using namespace std::string_view_literals;
namespace fs = std::filesystem;

constexpr auto attemptHeader = "beat-journal-attempt-v2"sv;
constexpr auto previousAttemptHeader = "beat-journal-attempt-v1"sv;
constexpr auto settingsHeader = "beat-journal-settings-v3"sv;
constexpr auto previousSettingsHeader = "beat-journal-settings-v2"sv;
constexpr auto legacySettingsHeader = "beat-journal-settings-v1"sv;
constexpr auto attemptFields = "id\tlevel_id\tmap_version\tcharacteristic\tdifficulty\tsong_name\t"
    "ended_at_ms\toutcome\tpractice\tstandard\tscore\traw_score\tmax_score\tmax_combo\t"
    "misses\tbad_cuts\tcut_notes\ttotal_notes\tduration_ms\trank\tfull_combo\tleft_accuracy\t"
    "right_accuracy\tprogress\tmodifiers"sv;
constexpr auto settingsFields = "sort\tsort_column\tcomparison_metric\tgraph_metric\trange\t"
    "graph_enabled\tshow_personal_best\tshow_best_accuracy\tshow_best_clear_rate\tshow_total_attempts\t"
    "show_failed\tshow_abandoned\tshow_practice\tenhanced_results\tcolumns\tseparate_no_fail"sv;
constexpr auto previousSettingsFields = settingsFields.substr(0, settingsFields.rfind('\t'));
constexpr std::size_t maxFileBytes = 65536;
constexpr std::size_t maxStringBytes = 2048;
constexpr std::size_t maxIdBytes = 96;
constexpr char hexDigits[] = "0123456789abcdef";

constexpr std::array outcomeNames{"cleared"sv, "failed"sv, "abandoned"sv};
constexpr std::array metricNames{"accuracy"sv, "clear-rate"sv, "misses"sv, "score"sv};
constexpr std::array sortNames{"newest"sv, "oldest"sv, "best-metric"sv};
constexpr std::array rangeNames{"last-10"sv, "last-25"sv, "last-50"sv, "all"sv};
constexpr std::array columnNames{
    "date"sv, "accuracy"sv, "clear-rate"sv, "misses"sv, "previous"sv, "personal-best"sv,
    "outcome"sv, "score"sv, "max-combo"sv, "bad-cuts"sv, "modifiers"sv, "duration"sv, "misses-and-bad-cuts"sv
};

std::mutex writeMutex;
std::atomic<unsigned> nextTempId = 0;

template <class Enum, std::size_t Size>
std::string_view enumName(Enum value, const std::array<std::string_view, Size>& names) {
    const auto index = static_cast<std::size_t>(value);
    return index < names.size() ? names[index] : std::string_view{};
}

template <class Enum, std::size_t Size>
bool parseEnum(std::string_view text, Enum& result,
               const std::array<std::string_view, Size>& names) {
    const auto found = std::ranges::find(names, text);
    if (found == names.end())
        return false;
    result = static_cast<Enum>(found - names.begin());
    return true;
}

std::string escape(std::string_view input) {
    std::string result;
    result.reserve(input.size());
    for (const char ch : input) {
        switch (ch) {
            case '\\': result += "\\\\"; break;
            case '\t': result += "\\t"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            default: result += ch; break;
        }
    }
    return result;
}

bool unescape(std::string_view text, std::string& result) {
    bool escaped = false;
    for (const char ch : text) {
        if (!escaped) {
            if (ch == '\\')
                escaped = true;
            else
                result += ch;
            continue;
        }
        switch (ch) {
            case '\\': result += '\\'; break;
            case 't': result += '\t'; break;
            case 'n': result += '\n'; break;
            case 'r': result += '\r'; break;
            default: return false;
        }
        escaped = false;
    }
    return !escaped;
}

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> result;
    for (auto position = text.find(separator); position != text.npos;
         position = text.find(separator)) {
        result.push_back(text.substr(0, position));
        text.remove_prefix(position + 1);
    }
    result.push_back(text);
    return result;
}

template <class T>
bool parseValue(std::string_view text, T& result) {
    if (text.empty())
        return false;
    if constexpr (std::is_same_v<T, bool>) {
        if (text != "0" && text != "1")
            return false;
        result = text == "1";
        return true;
    } else if constexpr (std::is_same_v<T, double>) {
        std::istringstream stream{std::string(text)};
        stream.imbue(std::locale::classic());
        return (stream >> std::noskipws >> result) && stream.eof() && std::isfinite(result);
    } else {
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, result);
        return parsed.ec == std::errc{} && parsed.ptr == end;
    }
}

template <class T>
bool parseOptional(std::string_view text, std::optional<T>& result) {
    if (text.empty())
        return true;
    T value{};
    if (!parseValue(text, value))
        return false;
    result = value;
    return true;
}

template <class T>
void appendOptional(std::ostream& output, const std::optional<T>& value) {
    output << '\t';
    if (value)
        output << *value;
}

bool validString(std::string_view value, std::size_t limit = maxStringBytes) {
    return value.size() <= limit && value.find('\0') == value.npos;
}

bool validMap(const MapKey& map) {
    return !map.levelId.empty() && validString(map.levelId)
        && !map.version.empty() && validString(map.version)
        && !map.characteristic.empty() && validString(map.characteristic)
        && map.difficulty >= 0;
}

template <class T>
bool nonNegative(const std::optional<T>& value) {
    return !value || *value >= 0;
}

bool validPercentage(const std::optional<double>& value) {
    return !value || (std::isfinite(*value) && *value >= 0 && *value <= 100);
}

bool validAttempt(const Attempt& attempt) {
    return !attempt.id.empty() && validString(attempt.id, maxIdBytes)
        && validMap(attempt.map) && attempt.endedAtMs > 0
        && !enumName(attempt.outcome, outcomeNames).empty()
        && validString(attempt.songName) && validString(attempt.rank)
        && validString(attempt.modifiers)
        && nonNegative(attempt.score) && nonNegative(attempt.rawScore) && nonNegative(attempt.maxScore)
        && nonNegative(attempt.maxCombo) && nonNegative(attempt.misses)
        && nonNegative(attempt.badCuts) && nonNegative(attempt.cutNotes)
        && nonNegative(attempt.totalNotes) && nonNegative(attempt.durationMs)
        && validPercentage(attempt.leftAccuracy) && validPercentage(attempt.rightAccuracy)
        && validPercentage(attempt.progress);
}

bool validSettings(const Settings& settings) {
    if (settings.columns.empty() || settings.columns.size() > columnNames.size()
        || enumName(settings.sort, sortNames).empty()
        || enumName(settings.sortColumn, columnNames).empty()
        || enumName(settings.comparisonMetric, metricNames).empty()
        || enumName(settings.graphMetric, metricNames).empty()
        || enumName(settings.range, rangeNames).empty())
        return false;

    std::array<bool, columnNames.size()> seen{};
    for (const auto column : settings.columns) {
        const auto index = static_cast<std::size_t>(column);
        if (index >= seen.size() || seen[index])
            return false;
        seen[index] = true;
    }
    return true;
}

std::string fingerprint(std::string_view text) {
    std::uint64_t hash = 14695981039346656037ull;
    for (const unsigned char byte : text) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    std::string hex(16, '0');
    for (auto it = hex.rbegin(); it != hex.rend(); ++it) {
        *it = hexDigits[hash & 0xf];
        hash >>= 4;
    }
    return hex;
}

std::string record(std::string_view header, std::string_view fields, std::string row) {
    std::string result;
    result.reserve(header.size() + fields.size() + row.size() + 20);
    result.append(header).append("\n").append(fields).append("\n");
    result.append(row).append("\n").append(fingerprint(row)).append("\n");
    return result;
}

std::string attemptText(const Attempt& attempt) {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::setprecision(std::numeric_limits<double>::max_digits10)
           << escape(attempt.id) << '\t' << escape(attempt.map.levelId) << '\t'
           << escape(attempt.map.version) << '\t' << escape(attempt.map.characteristic) << '\t'
           << attempt.map.difficulty << '\t' << escape(attempt.songName) << '\t'
           << attempt.endedAtMs << '\t' << enumName(attempt.outcome, outcomeNames) << '\t'
           << attempt.practice << '\t' << attempt.standard;
    appendOptional(output, attempt.score);
    appendOptional(output, attempt.rawScore);
    appendOptional(output, attempt.maxScore);
    appendOptional(output, attempt.maxCombo);
    appendOptional(output, attempt.misses);
    appendOptional(output, attempt.badCuts);
    appendOptional(output, attempt.cutNotes);
    appendOptional(output, attempt.totalNotes);
    appendOptional(output, attempt.durationMs);
    output << '\t' << escape(attempt.rank);
    appendOptional(output, attempt.fullCombo);
    appendOptional(output, attempt.leftAccuracy);
    appendOptional(output, attempt.rightAccuracy);
    appendOptional(output, attempt.progress);
    output << '\t' << escape(attempt.modifiers);
    return record(attemptHeader, attemptFields, std::move(output).str());
}

std::optional<std::string_view> recordLine(std::string_view text, std::string_view header,
                                           std::string_view previousHeader, std::string_view fields) {
    auto lines = split(text, '\n');
    if (lines.size() < 4 || !lines.back().empty())
        return std::nullopt;
    for (auto& line : lines) {
        if (line.ends_with('\r'))
            line.remove_suffix(1);
    }
    if (lines[1] != fields)
        return std::nullopt;
    if (!previousHeader.empty() && lines[0] == previousHeader && lines.size() == 4)
        return lines[2];
    if (lines[0] != header || lines.size() != 5 || lines[3] != fingerprint(lines[2]))
        return std::nullopt;
    return lines[2];
}

std::optional<Attempt> parseAttempt(std::string_view text) {
    const auto line = recordLine(text, attemptHeader, previousAttemptHeader, attemptFields);
    if (!line)
        return std::nullopt;
    const auto fields = split(*line, '\t');
    Attempt attempt;
    if (fields.size() != 25
        || !unescape(fields[0], attempt.id)
        || !unescape(fields[1], attempt.map.levelId)
        || !unescape(fields[2], attempt.map.version)
        || !unescape(fields[3], attempt.map.characteristic)
        || !parseValue(fields[4], attempt.map.difficulty)
        || !unescape(fields[5], attempt.songName)
        || !parseValue(fields[6], attempt.endedAtMs)
        || !parseEnum(fields[7], attempt.outcome, outcomeNames)
        || !parseValue(fields[8], attempt.practice)
        || !parseValue(fields[9], attempt.standard)
        || !parseOptional(fields[10], attempt.score)
        || !parseOptional(fields[11], attempt.rawScore)
        || !parseOptional(fields[12], attempt.maxScore)
        || !parseOptional(fields[13], attempt.maxCombo)
        || !parseOptional(fields[14], attempt.misses)
        || !parseOptional(fields[15], attempt.badCuts)
        || !parseOptional(fields[16], attempt.cutNotes)
        || !parseOptional(fields[17], attempt.totalNotes)
        || !parseOptional(fields[18], attempt.durationMs)
        || !unescape(fields[19], attempt.rank)
        || !parseOptional(fields[20], attempt.fullCombo)
        || !parseOptional(fields[21], attempt.leftAccuracy)
        || !parseOptional(fields[22], attempt.rightAccuracy)
        || !parseOptional(fields[23], attempt.progress)
        || !unescape(fields[24], attempt.modifiers)
        || !validAttempt(attempt))
        return std::nullopt;
    return attempt;
}

std::string settingsText(const Settings& settings) {
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << enumName(settings.sort, sortNames) << '\t'
           << enumName(settings.sortColumn, columnNames) << '\t'
           << enumName(settings.comparisonMetric, metricNames) << '\t'
           << enumName(settings.graphMetric, metricNames) << '\t'
           << enumName(settings.range, rangeNames) << '\t'
           << settings.graphEnabled << '\t' << settings.showPersonalBest << '\t'
           << settings.showBestAccuracy << '\t' << settings.showBestClearRate << '\t'
           << settings.showTotalAttempts << '\t' << settings.showFailed << '\t'
           << settings.showAbandoned << '\t' << settings.showPractice << '\t'
           << settings.enhancedResults << '\t';
    std::string_view separator;
    for (const auto column : settings.columns) {
        output << separator << enumName(column, columnNames);
        separator = ",";
    }
    output << '\t' << settings.separateNoFail;
    return record(settingsHeader, settingsFields, std::move(output).str());
}

Settings parseSettings(std::string_view text) {
    const bool latest = text.starts_with(settingsHeader);
    const auto line = latest ? recordLine(text, settingsHeader, {}, settingsFields)
        : recordLine(text, previousSettingsHeader, legacySettingsHeader, previousSettingsFields);
    if (!line)
        return {};
    const auto fields = split(*line, '\t');
    Settings settings;
    if (fields.size() != (latest ? 16u : 15u)
        || !parseEnum(fields[0], settings.sort, sortNames)
        || !parseEnum(fields[1], settings.sortColumn, columnNames)
        || !parseEnum(fields[2], settings.comparisonMetric, metricNames)
        || !parseEnum(fields[3], settings.graphMetric, metricNames)
        || !parseEnum(fields[4], settings.range, rangeNames)
        || !parseValue(fields[5], settings.graphEnabled)
        || !parseValue(fields[6], settings.showPersonalBest)
        || !parseValue(fields[7], settings.showBestAccuracy)
        || !parseValue(fields[8], settings.showBestClearRate)
        || !parseValue(fields[9], settings.showTotalAttempts)
        || !parseValue(fields[10], settings.showFailed)
        || !parseValue(fields[11], settings.showAbandoned)
        || !parseValue(fields[12], settings.showPractice)
        || !parseValue(fields[13], settings.enhancedResults)
        || (latest && !parseValue(fields[15], settings.separateNoFail)))
        return {};

    settings.columns.clear();
    for (const auto field : split(fields[14], ',')) {
        Column column{};
        if (!parseEnum(field, column, columnNames))
            return {};
        settings.columns.push_back(column);
    }
    return validSettings(settings) ? settings : Settings{};
}

std::optional<std::string> readSmallFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size < 0 || size > static_cast<std::streamoff>(maxFileBytes))
        return std::nullopt;
    std::string result(static_cast<std::size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(result.data(), static_cast<std::streamsize>(size)))
        return std::nullopt;
    return result;
}

bool writeSynced(const fs::path& path, std::string_view text) {
#ifdef _WIN32
    std::FILE* stream = _wfopen(path.c_str(), L"wb");
#else
    std::FILE* stream = std::fopen(path.c_str(), "wb");
#endif
    if (!stream)
        return false;

    bool success = std::fwrite(text.data(), 1, text.size(), stream) == text.size()
        && std::fflush(stream) == 0;
    if (success) {
#ifdef _WIN32
        success = _commit(_fileno(stream)) == 0;
#else
        success = ::fsync(fileno(stream)) == 0;
#endif
    }
    return std::fclose(stream) == 0 && success;
}

bool writeAtomically(const fs::path& destination, std::string_view text) {
    std::error_code error;
    fs::create_directories(destination.parent_path(), error);
    if (error)
        return false;

    const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto temp = destination;
    temp += "." + std::to_string(timestamp) + "." + std::to_string(nextTempId++) + ".tmp";
    if (writeSynced(temp, text)) {
#ifdef _WIN32
        if (MoveFileExW(temp.c_str(), destination.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
#else
        fs::rename(temp, destination, error);
        if (!error)
            return true;
#endif
    }
    fs::remove(temp, error);
    return false;
}

std::string encodeFilename(std::string_view value) {
    std::string result;
    result.reserve(value.size() * 2);
    for (const unsigned char byte : value) {
        result += hexDigits[byte >> 4];
        result += hexDigits[byte & 0xf];
    }
    return result;
}

std::string mapFolder(const MapKey& map) {
    const auto key = escape(map.levelId) + "\t" + escape(map.version) + "\t"
        + escape(map.characteristic) + "\t" + std::to_string(map.difficulty);
    // Keep directory names short and stable across architectures and processes.
    return fingerprint(key);
}

fs::path attemptFilename(const Attempt& attempt) {
    return encodeFilename(attempt.id) + ".tsv";
}

std::optional<Attempt> loadAttempt(const fs::path& path) {
    const auto text = readSmallFile(path);
    return text ? parseAttempt(*text) : std::nullopt;
}

bool earlier(const Attempt& first, const Attempt& second) {
    return std::tie(first.endedAtMs, first.id) < std::tie(second.endedAtMs, second.id);
}

void loadFolder(const fs::path& path, std::vector<Attempt>& result, const MapKey* map = nullptr) {
    std::error_code error;
    for (fs::directory_iterator entry(path, error), end; !error && entry != end;
         entry.increment(error)) {
        const auto& file = entry->path();
        std::error_code typeError;
        if (file.extension() != ".tsv" || !entry->is_regular_file(typeError))
            continue;
        auto attempt = loadAttempt(file);
        if (attempt && (!map || attempt->map == *map)
            && file.filename() == attemptFilename(*attempt)
            && path.filename() == mapFolder(attempt->map))
            result.push_back(std::move(*attempt));
    }
}

template <class T>
std::optional<double> percentage(const std::optional<T>& numerator,
                                 const std::optional<T>& denominator) {
    if (!numerator || !denominator || *denominator <= 0 || *numerator < 0
        || *numerator > *denominator)
        return std::nullopt;
    return 100.0 * static_cast<double>(*numerator) / static_cast<double>(*denominator);
}

template <class T>
std::optional<double> count(const std::optional<T>& value) {
    return value && *value >= 0 ? std::optional<double>{static_cast<double>(*value)} : std::nullopt;
}

bool visible(const Attempt& attempt, const Settings& settings) {
    return (settings.showFailed || attempt.outcome != Outcome::Failed)
        && (settings.showAbandoned || attempt.outcome != Outcome::Abandoned)
        && (settings.showPractice || !attempt.practice);
}

bool better(double candidate, double best, Metric metric) {
    return metric == Metric::Misses ? candidate < best : candidate > best;
}

std::optional<double> sortableValue(const Attempt& attempt, Column column) {
    switch (column) {
        case Column::Accuracy: return metricValue(attempt, Metric::Accuracy);
        case Column::ClearRate: return metricValue(attempt, Metric::ClearRate);
        case Column::Misses: return metricValue(attempt, Metric::Misses);
        case Column::Score: return metricValue(attempt, Metric::Score);
        case Column::MaxCombo: return count(attempt.maxCombo);
        case Column::BadCuts: return count(attempt.badCuts);
        case Column::Duration: return count(attempt.durationMs);
        case Column::Outcome: return static_cast<double>(attempt.outcome);
        default: return std::nullopt;
    }
}

std::size_t graphLimit(Range range, std::size_t count) {
    switch (range) {
        case Range::Last10: return std::min<std::size_t>(10, count);
        case Range::Last25: return std::min<std::size_t>(25, count);
        case Range::Last50: return std::min<std::size_t>(50, count);
        case Range::All: return count;
    }
    return count;
}

} // namespace

Store::Store(fs::path root) : root_(std::move(root)) {}

bool Store::append(const Attempt& attempt) {
    if (!validAttempt(attempt))
        return false;
    const std::scoped_lock lock(writeMutex);
    const auto path = root_ / "attempts" / mapFolder(attempt.map) / attemptFilename(attempt);
    const auto existing = loadAttempt(path);
    if (existing)
        return *existing == attempt;

    // Keep valid records append-only, even if a future schema cannot be decoded here.
    std::error_code error;
    if (fs::exists(path, error) || error)
        return false;
    return writeAtomically(path, attemptText(attempt));
}

std::vector<Attempt> Store::load() const {
    std::vector<Attempt> result;
    std::error_code error;
    const auto directory = root_ / "attempts";
    for (fs::directory_iterator entry(directory, error), end; !error && entry != end;
         entry.increment(error)) {
        std::error_code typeError;
        if (entry->is_directory(typeError))
            loadFolder(entry->path(), result);
    }
    std::ranges::sort(result, earlier);
    return result;
}

std::vector<Attempt> Store::load(const MapKey& map) const {
    std::vector<Attempt> result;
    if (validMap(map))
        loadFolder(root_ / "attempts" / mapFolder(map), result, &map);
    std::ranges::sort(result, earlier);
    return result;
}

Settings Store::loadSettings() const {
    const auto text = readSmallFile(root_ / "settings.tsv");
    return text ? parseSettings(*text) : Settings{};
}

bool Store::saveSettings(const Settings& settings) {
    if (!validSettings(settings))
        return false;
    const std::scoped_lock lock(writeMutex);
    return writeAtomically(root_ / "settings.tsv", settingsText(settings));
}

std::optional<double> metricValue(const Attempt& attempt, Metric metric) {
    switch (metric) {
        case Metric::Accuracy: return percentage(attempt.rawScore, attempt.maxScore);
        case Metric::ClearRate: return percentage(attempt.cutNotes, attempt.totalNotes);
        case Metric::Misses: return count(attempt.misses);
        case Metric::Score: return count(attempt.score);
    }
    return std::nullopt;
}

std::optional<ComparisonGroup> comparisonGroup(const Attempt& attempt) {
    if (attempt.practice || attempt.outcome != Outcome::Cleared)
        return std::nullopt;
    if (attempt.standard)
        return ComparisonGroup::Standard;
    if (attempt.modifiers == "No Fail")
        return ComparisonGroup::NoFail;
    return std::nullopt;
}

ComparisonGroup latestComparisonGroup(std::span<const Attempt> attempts) {
    const Attempt* latest = nullptr;
    auto group = ComparisonGroup::Standard;
    for (const auto& attempt : attempts) {
        if (const auto candidate = comparisonGroup(attempt); candidate && (!latest || earlier(*latest, attempt))) {
            latest = &attempt;
            group = *candidate;
        }
    }
    return group;
}

std::vector<Attempt> query(std::span<const Attempt> attempts, const MapKey& map,
                           const Settings& settings) {
    std::vector<Attempt> result;
    for (const auto& attempt : attempts) {
        if (attempt.map == map && visible(attempt, settings))
            result.push_back(attempt);
    }
    std::ranges::sort(result, [&](const Attempt& first, const Attempt& second) {
        if (settings.sort == Sort::Oldest)
            return earlier(first, second);
        if (settings.sort == Sort::BestMetric) {
            const auto column = settings.sortColumn;
            const auto a = sortableValue(first, column);
            const auto b = sortableValue(second, column);
            if (a != b) {
                if (!a || !b)
                    return a.has_value();
                return column == Column::Misses || column == Column::BadCuts || column == Column::Outcome
                    ? *a < *b : *a > *b;
            }
        }
        return earlier(second, first);
    });
    return result;
}

ComparisonResult compare(std::span<const Attempt> attempts, const Attempt& current, Metric metric,
                         bool separateNoFail) {
    ComparisonResult result;
    const auto group = comparisonGroup(current);
    if (!group || !metricValue(current, metric))
        return result;

    const Attempt* previous = nullptr;
    const Attempt* personalBest = nullptr;
    std::optional<double> bestValue;
    for (const auto& candidate : attempts) {
        const auto candidateGroup = comparisonGroup(candidate);
        if (candidate.id == current.id || candidate.map != current.map || !earlier(candidate, current)
            || !candidateGroup || (separateNoFail && candidateGroup != group))
            continue;
        const auto value = metricValue(candidate, metric);
        if (!value)
            continue;
        if (!previous || earlier(*previous, candidate))
            previous = &candidate;
        if (!bestValue || better(*value, *bestValue, metric)
            || (*value == *bestValue && earlier(candidate, *personalBest))) {
            bestValue = value;
            personalBest = &candidate;
        }
    }
    if (previous)
        result.previous = *previous;
    if (personalBest)
        result.personalBest = *personalBest;
    return result;
}

std::vector<ComparisonValues> compareEach(std::span<const Attempt> attempts, Metric metric, bool separateNoFail) {
    std::vector<std::size_t> chronological(attempts.size());
    std::iota(chronological.begin(), chronological.end(), std::size_t{0});
    std::ranges::sort(chronological, [&](std::size_t first, std::size_t second) {
        const auto& a = attempts[first];
        const auto& b = attempts[second];
        return a.map == b.map ? earlier(a, b) : a.map < b.map;
    });

    std::vector<ComparisonValues> result(attempts.size());
    const MapKey* map = nullptr;
    std::array<ComparisonValues, 2> baselines{};
    for (const auto index : chronological) {
        const auto& attempt = attempts[index];
        if (!map || *map != attempt.map) {
            map = &attempt.map;
            baselines = {};
        }
        const auto group = comparisonGroup(attempt);
        if (!group)
            continue;
        const auto value = metricValue(attempt, metric);
        if (!value)
            continue;
        auto& baseline = baselines[separateNoFail ? static_cast<std::size_t>(*group) : 0];
        result[index] = baseline;
        baseline.previous = value;
        if (!baseline.personalBest || better(*value, *baseline.personalBest, metric))
            baseline.personalBest = value;
    }
    return result;
}

Summary summarize(std::span<const Attempt> attempts, std::optional<ComparisonGroup> group) {
    Summary result;
    result.total = attempts.size();
    std::size_t accuracyCount = 0;
    std::size_t clearRateCount = 0;
    double accuracySum = 0;
    double clearRateSum = 0;
    for (const auto& attempt : attempts) {
        switch (attempt.outcome) {
            case Outcome::Cleared: ++result.cleared; break;
            case Outcome::Failed: ++result.failed; break;
            case Outcome::Abandoned: ++result.abandoned; break;
        }
        if (attempt.practice)
            ++result.practice;
        const auto attemptGroup = comparisonGroup(attempt);
        if (!attemptGroup || (group && attemptGroup != group))
            continue;

        if (const auto accuracy = metricValue(attempt, Metric::Accuracy)) {
            accuracySum += *accuracy;
            ++accuracyCount;
            if (!result.bestAccuracy || *accuracy > *result.bestAccuracy)
                result.bestAccuracy = *accuracy;
        }
        if (const auto clearRate = metricValue(attempt, Metric::ClearRate)) {
            clearRateSum += *clearRate;
            ++clearRateCount;
            if (!result.bestClearRate || *clearRate > *result.bestClearRate)
                result.bestClearRate = *clearRate;
        }
    }
    if (accuracyCount)
        result.averageAccuracy = accuracySum / static_cast<double>(accuracyCount);
    if (clearRateCount)
        result.averageClearRate = clearRateSum / static_cast<double>(clearRateCount);
    return result;
}

GraphData graph(std::span<const Attempt> attempts, const Settings& settings,
                std::optional<ComparisonGroup> group) {
    GraphData result;
    if (!settings.graphEnabled)
        return result;
    if (!group && settings.separateNoFail)
        group = latestComparisonGroup(attempts);
    for (const auto& attempt : attempts) {
        const auto attemptGroup = comparisonGroup(attempt);
        if (!attemptGroup || (group && attemptGroup != group))
            continue;
        const auto value = metricValue(attempt, settings.graphMetric);
        if (!value)
            continue;
        result.points.push_back({attempt.id, attempt.endedAtMs, value, attempt.outcome, attempt.practice});
        if (settings.showPersonalBest
            && (!result.personalBest || better(*value, *result.personalBest, settings.graphMetric)))
            result.personalBest = *value;
    }
    std::ranges::sort(result.points, [](const GraphPoint& first, const GraphPoint& second) {
        return std::tie(first.endedAtMs, first.attemptId) < std::tie(second.endedAtMs, second.attemptId);
    });
    const auto limit = static_cast<std::ptrdiff_t>(graphLimit(settings.range, result.points.size()));
    result.points.erase(result.points.begin(), result.points.end() - limit);
    return result;
}

} // namespace beat_journal
