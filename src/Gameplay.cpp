#include "Gameplay.hpp"
#include "HistoryUI.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <limits>
#include <random>
#include <utility>

#include <android/log.h>

#include "GlobalNamespace/BeatmapCharacteristicExtensions.hpp"
#include "GlobalNamespace/BeatmapKey.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "GlobalNamespace/BeatmapObjectExecutionRatingsRecorder.hpp"
#include "GlobalNamespace/GameMode.hpp"
#include "GlobalNamespace/GameplayCoreInstaller.hpp"
#include "GlobalNamespace/GameplayModifiers.hpp"
#include "GlobalNamespace/IReadonlyBeatmapData.hpp"
#include "GlobalNamespace/LevelCompletionResults.hpp"
#include "GlobalNamespace/MenuTransitionsHelper.hpp"
#include "GlobalNamespace/NoteData.hpp"
#include "GlobalNamespace/NoteExecutionRating.hpp"
#include "GlobalNamespace/PracticeSettings.hpp"
#include "GlobalNamespace/PrepareLevelCompletionResults.hpp"
#include "GlobalNamespace/RankModel.hpp"
#include "GlobalNamespace/ScoreModel.hpp"
#include "GlobalNamespace/StandardLevelScenesTransitionSetupData.hpp"
#include "System/Collections/Generic/List_1.hpp"
#include "beatsaber-hook/shared/hooking.hpp"
#include "bsml/shared/BSML.hpp"
#include "custom-types/shared/register.hpp"
#include "paper2_scotland2/shared/logger.hpp"
#include "scotland2/shared/loader.hpp"

namespace beat_journal {
namespace {
using namespace GlobalNamespace;

constexpr char modId[] = "BeatJournal";
constexpr auto logger = Paper::ConstLoggerContext(modId);
constexpr auto storage = "/sdcard/ModData/com.beatgames.beatsaber/Mods/BeatJournal";
const modloader::ModInfo modInfo{modId, BEAT_JOURNAL_VERSION, 0};

Store& journal() {
    static Store store(storage);
    return store;
}

struct NoteStatistics {
    std::optional<int> total;
    std::optional<int> maximum;
    std::optional<int> good;
    std::optional<int> bad;
    std::optional<int> missed;
};

struct PreparedResult {
    const LevelCompletionResults* instance;
    NoteStatistics notes;
};

std::optional<PreparedResult> prepared;
std::optional<Attempt> latest;
ComparisonResult latestBaselines;
const LevelCompletionResults* latestInstance = nullptr;

std::string utf8(StringW value) {
    return value ? static_cast<std::string>(value) : std::string{};
}

std::string rankName(RankModel::Rank rank) {
    if (rank == RankModel::Rank::SSS) return "SSS";
    if (rank == RankModel::Rank::SS) return "SS";
    if (rank == RankModel::Rank::S) return "S";
    if (rank == RankModel::Rank::A) return "A";
    if (rank == RankModel::Rank::B) return "B";
    if (rank == RankModel::Rank::C) return "C";
    if (rank == RankModel::Rank::D) return "D";
    if (rank == RankModel::Rank::E) return "E";
    return {};
}

std::string modifierNames(GameplayModifiers* modifiers, PracticeSettings* practice) {
    std::string names;
    const auto add = [&names](bool active, std::string_view name) {
        if (!active) return;
        if (!names.empty()) names += ", ";
        names += name;
    };
    if (modifiers) {
        using Speed = GameplayModifiers::SongSpeed;
        using Obstacles = GameplayModifiers::EnabledObstacleType;
        add(modifiers->noFailOn0Energy, "No Fail");
        add(modifiers->instaFail, "Insta Fail");
        add(modifiers->failOnSaberClash, "Fail on Saber Clash");
        add(modifiers->energyType == GameplayModifiers::EnergyType::Battery, "Battery Energy");
        add(modifiers->enabledObstacleType == Obstacles::NoObstacles, "No Obstacles");
        add(modifiers->enabledObstacleType == Obstacles::FullHeightOnly, "Full-height Obstacles Only");
        add(modifiers->noBombs, "No Bombs");
        add(modifiers->noArrows, "No Arrows");
        add(modifiers->disappearingArrows, "Disappearing Arrows");
        add(modifiers->ghostNotes, "Ghost Notes");
        add(modifiers->fastNotes, "Fast Notes");
        add(modifiers->smallCubes, "Small Notes");
        add(modifiers->strictAngles, "Strict Angles");
        add(modifiers->proMode, "Pro Mode");
        add(modifiers->zenMode, "Zen Mode");
        add(modifiers->songSpeed == Speed::Slower, "Slower Song");
        add(modifiers->songSpeed == Speed::Faster, "Faster Song");
        add(modifiers->songSpeed == Speed::SuperFast, "Super Fast Song");
    }
    if (practice) {
        add(true, std::format("Practice {:.0f}% speed, {:.1f}s start",
                              practice->get_songSpeedMul() * 100, practice->get_startSongTime()));
    }
    return names;
}

void readMapTotals(IReadonlyBeatmapData* data, NoteStatistics& stats) {
    if (!data) return;
    const auto count = data->get_cuttableScoringObjectsCount();
    if (count >= 0) stats.total = count;
    const auto maximum = ScoreModel::ComputeMaxMultipliedScoreForBeatmap(data);
    if (maximum > 0) stats.maximum = maximum;
}

NoteStatistics readNotes(PrepareLevelCompletionResults* self, LevelCompletionResults* result) {
    NoteStatistics stats;
    readMapTotals(self->_beatmapData, stats);

    // The game already records completed scoring events. Classify those events
    // once, with no callbacks added to scoring or the gameplay update loop.
    auto recorder = self->_beatmapObjectExecutionRatingsRecorder;
    if (!recorder) return stats;
    auto* ratings = recorder->get_beatmapObjectExecutionRatings();
    if (!ratings) return stats;
    const auto count = ratings->get_Count();
    using Scoring = NoteData::ScoringType;
    using Rating = NoteExecutionRating::Rating;
    const auto* noteRatingClass = i2c::class_of<NoteExecutionRating*>();
    int good = 0;
    int bad = 0;
    int missed = 0;
    for (int index = 0; index < count; ++index) {
        const auto* item = ratings->get_Item(index);
        if (!item || reinterpret_cast<const Il2CppObject*>(item)->klass != noteRatingClass) continue;
        const auto* note = static_cast<const NoteExecutionRating*>(item);
        if (note->scoringType == Scoring::Ignore || note->scoringType == Scoring::NoScore) continue;
        if (note->rating == Rating::GoodCut) ++good;
        if (note->rating == Rating::BadCut) ++bad;
        if (note->rating == Rating::Miss) ++missed;
    }
    if (good + bad + missed > 0 || result->goodCutsCount + result->badCutsCount + result->missedCutsCount == 0) {
        stats.good = good;
        stats.bad = bad;
        stats.missed = missed;
    }
    return stats;
}

std::string attemptId(std::int64_t endTime) {
    static std::random_device random;
    return std::format("{:016x}-{:08x}{:08x}{:08x}{:08x}",
                       endTime, random(), random(), random(), random());
}

Outcome outcomeOf(LevelCompletionResults* result) {
    using State = LevelCompletionResultsBase::LevelEndStateType;
    if (result->levelEndStateType == State::Cleared) return Outcome::Cleared;
    if (result->levelEndStateType == State::Failed) return Outcome::Failed;
    return Outcome::Abandoned;
}

void saveAttempt(StandardLevelScenesTransitionSetupData* setup, LevelCompletionResults* result) {
    using Mode = GameMode;
    const auto mode = setup->get_gameMode();
    auto* level = setup->get_beatmapLevel();
    if (!level) return;

    Attempt attempt;
    attempt.map = makeMapKey(setup->get_beatmapKey(), level);
    if (attempt.map.levelId.empty()) return;
    attempt.songName = utf8(level->songName);
    attempt.endedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    attempt.id = attemptId(attempt.endedAtMs);
    attempt.outcome = outcomeOf(result);
    auto* practice = setup->get_practiceSettings();
    auto* mods = setup->get_gameplayModifiers();
    attempt.practice = mode == Mode::Practice || practice;
    attempt.standard = mode == Mode::Solo && !attempt.practice && !result->invalidated &&
                       mods && mods->IsWithoutModifiers();
    attempt.modifiers = modifierNames(mods, practice);

    const auto score = result->score;
    auto stats = prepared && prepared->instance == result ? prepared->notes : NoteStatistics{};
    if (!stats.total)
        readMapTotals(setup->get_transformedBeatmapData(), stats);
    attempt.score = std::max(0, score.modified);
    attempt.rawScore = std::max(0, score.multiplied);
    attempt.maxScore = stats.maximum;
    if (!attempt.maxScore && attempt.outcome == Outcome::Cleared && !attempt.practice && score.maxMultiplied > 0) {
        attempt.maxScore = score.maxMultiplied;
    }
    attempt.totalNotes = stats.total;
    attempt.cutNotes = stats.good.value_or(std::max(0, result->goodCutsCount));
    attempt.badCuts = stats.bad.value_or(std::max(0, result->badCutsCount));
    attempt.misses = stats.missed.value_or(std::max(0, result->missedCutsCount));
    attempt.maxCombo = std::max(0, result->maxCombo);
    attempt.fullCombo = result->fullCombo && attempt.outcome == Outcome::Cleared;
    attempt.rank = rankName(result->rank);

    if (attempt.outcome == Outcome::Cleared) {
        attempt.progress = 100;
    } else if (level->songDuration > 0 && std::isfinite(result->endSongTime)) {
        attempt.progress = std::clamp(100.0 * result->endSongTime / level->songDuration, 0.0, 100.0);
    }
    const auto duration = 1000.0 * (result->endSongTime - result->startSongTime);
    if (duration >= 0 && duration < std::numeric_limits<int>::max()) {
        attempt.durationMs = static_cast<int>(duration);
    }

    auto& store = journal();
    const auto settings = store.loadSettings();
    latestBaselines = compare(store.load(attempt.map), attempt, settings.comparisonMetric, settings.separateNoFail);
    if (store.append(attempt)) {
        logger.info("Saved playthrough (outcome {}, scored objects {}/{})",
                    static_cast<int>(attempt.outcome), attempt.cutNotes.value_or(-1), attempt.totalNotes.value_or(-1));
    } else {
        logger.error("Could not save a playthrough to the journal");
    }
    latest = std::move(attempt);
    latestInstance = result;
}

MAKE_HOOK_MATCH(GameplayCoreInstalled, &GameplayCoreInstaller::InstallBindings, void, GameplayCoreInstaller* self) {
    prepared.reset();
    latest.reset();
    latestBaselines = {};
    latestInstance = nullptr;
    GameplayCoreInstalled(self);
}

MAKE_HOOK_MATCH(PrepareResults, &PrepareLevelCompletionResults::FillLevelCompletionResults, LevelCompletionResults*,
                PrepareLevelCompletionResults* self, LevelCompletionResultsBase::LevelEndStateType state,
                LevelCompletionResultsBase::LevelEndAction action) {
    auto* result = PrepareResults(self, state, action);
    if (result) {
        try {
            prepared = PreparedResult{result, readNotes(self, result)};
        } catch (const std::exception& error) {
            logger.error("Could not read scoring data: {}", error.what());
        }
    }
    return result;
}

MAKE_HOOK_MATCH(FinishStandardLevel, &MenuTransitionsHelper::HandleMainGameSceneDidFinish, void,
                MenuTransitionsHelper* self, StandardLevelScenesTransitionSetupData* setup, LevelCompletionResults* result) {
    if (setup && result && result != latestInstance) {
        try {
            saveAttempt(setup, result);
        } catch (const std::exception& error) {
            logger.error("Could not process a playthrough: {}", error.what());
        }
    }
    prepared.reset();
    FinishStandardLevel(self, setup, result);
}
} // namespace

MapKey makeMapKey(GlobalNamespace::BeatmapKey key, GlobalNamespace::BeatmapLevel* level) {
    auto id = utf8(key.levelId);
    if (id.empty()) return {};
    auto characteristic = utf8(BeatmapCharacteristicExtensions::SerializedName(key.characteristic));
    if (characteristic.empty()) characteristic = "Characteristic " + std::to_string(key.characteristic.value__);
    constexpr std::string_view custom = "custom_level_";
    const auto version = id.starts_with(custom) && id.size() > custom.size() ? id.substr(custom.size())
        : "official/" + std::to_string(level ? level->version : 0);
    return {std::move(id), version, std::move(characteristic), key.difficulty.value__};
}

const Attempt* latestResults() {
    return latest ? &*latest : nullptr;
}

const Attempt* latestResultsFor(const GlobalNamespace::LevelCompletionResults* results) {
    return results && results == latestInstance ? latestResults() : nullptr;
}

const ComparisonResult& latestComparison() {
    return latestBaselines;
}

extern "C" __attribute__((visibility("default"))) void setup(CModInfo* info) {
    *info = modInfo.to_c();
}

extern "C" __attribute__((visibility("default"))) void late_load() {
    custom_types::Register::AutoRegister();
    BSML::Init();
    INSTALL_HOOK(logger, GameplayCoreInstalled);
    INSTALL_HOOK(logger, PrepareResults);
    INSTALL_HOOK(logger, FinishStandardLevel);
    installHistoryUI(journal());
    __android_log_write(ANDROID_LOG_INFO, modId, "Beat Journal initialized");
}

} // namespace beat_journal
