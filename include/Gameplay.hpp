#pragma once

#include "History.hpp"

namespace GlobalNamespace {
struct BeatmapKey;
class BeatmapLevel;
class LevelCompletionResults;
}

namespace beat_journal {

MapKey makeMapKey(GlobalNamespace::BeatmapKey key, GlobalNamespace::BeatmapLevel* level);
const Attempt* latestResults();
const Attempt* latestResultsFor(const GlobalNamespace::LevelCompletionResults* results);
const ComparisonResult& latestComparison();

} // namespace beat_journal
