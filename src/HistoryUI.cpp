#include "HistoryUI.hpp"

#include "Gameplay.hpp"
#include "History.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "GlobalNamespace/BeatmapKey.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "GlobalNamespace/BeatmapLevelPack.hpp"
#include "GlobalNamespace/LeaderboardViewController.hpp"
#include "GlobalNamespace/PlatformLeaderboardViewController.hpp"
#include "GlobalNamespace/ResultsViewController.hpp"
#include "GlobalNamespace/SinglePlayerLevelSelectionFlowCoordinator.hpp"
#include "GlobalNamespace/SoloFreePlayFlowCoordinator.hpp"
#include "HMUI/Touchable.hpp"
#include "HMUI/ViewController.hpp"
#include "TMPro/TextAlignmentOptions.hpp"
#include "TMPro/TextMeshProUGUI.hpp"
#include "TMPro/TextOverflowModes.hpp"
#include "TMPro/TextWrappingModes.hpp"
#include "UnityEngine/CanvasGroup.hpp"
#include "UnityEngine/Canvas.hpp"
#include "UnityEngine/AdditionalCanvasShaderChannels.hpp"
#include "UnityEngine/Events/UnityAction.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Quaternion.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/RenderMode.hpp"
#include "UnityEngine/Sprite.hpp"
#include "UnityEngine/Texture2D.hpp"
#include "UnityEngine/UI/CanvasScaler.hpp"
#include "UnityEngine/UI/ContentSizeFitter.hpp"
#include "UnityEngine/UI/Image.hpp"
#include "bsml/shared/BSML-Lite.hpp"
#include "bsml/shared/BSML.hpp"
#include "bsml/shared/Helpers/getters.hpp"
#include "beatsaber-hook/shared/hooking.hpp"
#include "custom-types/shared/macros.hpp"
#include "paper2_scotland2/shared/logger.hpp"

DECLARE_CLASS_CODEGEN(BeatJournal, JournalSettingsViewController, HMUI::ViewController) {
    DECLARE_DEFAULT_CTOR();

    DECLARE_OVERRIDE_METHOD_MATCH(
        void, DidActivate, &HMUI::ViewController::DidActivate,
        bool firstActivation, bool addedToHierarchy, bool screenSystemEnabling
    );
};

DEFINE_TYPE(BeatJournal, JournalSettingsViewController);

namespace beat_journal {
namespace {

using namespace GlobalNamespace;
using namespace UnityEngine;
using Button = UI::Button;
using Text = HMUI::CurvedTextMeshPro;
using Align = TMPro::TextAlignmentOptions;

constexpr auto logger = Paper::ConstLoggerContext("BeatJournal");
constexpr float panelWidth = 72;
constexpr float panelHeight = 62;
constexpr std::size_t rowsPerPage = 6;
constexpr std::size_t columnsPerPage = 6;
constexpr std::size_t pointsPerPage = 40;

const Color backdrop{0.035f, 0.045f, 0.080f, 1};
const Color card{0.090f, 0.120f, 0.180f, 1};
const Color alternate{0.065f, 0.090f, 0.145f, 1};
const Color grid{0.22f, 0.27f, 0.36f, 1};
const Color neutral{0.93f, 0.96f, 1, 1};
const Color muted{0.65f, 0.72f, 0.82f, 1};
const Color cyan{0.29f, 0.78f, 1, 1};
const Color green{0.45f, 0.92f, 0.60f, 1};
const Color amber{1, 0.78f, 0.34f, 1};
const Color red{1, 0.48f, 0.55f, 1};

Store* journal = nullptr;

constexpr auto metrics = std::to_array<std::string_view>({"Accuracy", "Clear Rate", "Misses", "Score"});
constexpr auto groupNames = std::to_array<std::string_view>({"Standard", "No Fail"});
constexpr auto ranges = std::to_array<std::string_view>({"Last 10", "Last 25", "Last 50", "All"});
constexpr auto sorts = std::to_array<std::string_view>({"Newest first", "Oldest first", "Best first"});
constexpr auto columnNames = std::to_array<std::string_view>({
    "Date", "Accuracy", "Clear Rate", "Misses", "Previous Delta", "Personal Best Delta",
    "Outcome", "Score", "Max Combo", "Bad Cuts", "Modifiers", "Duration", "Misses + Bad Cuts"
});
constexpr auto columnHeaders = std::to_array<std::string_view>({
    "Date", "Acc.", "Clear Rate", "Misses", "To Prev.", "To PB",
    "Outcome", "Score", "Combo", "Bad Cuts", "Mods", "Time", "Miss + Bad"
});
constexpr auto sortedColumnChoices = std::to_array<Column>({
    Column::Accuracy, Column::ClearRate, Column::Misses, Column::Score,
    Column::MaxCombo, Column::BadCuts, Column::Duration, Column::Outcome
});
constexpr auto sortedColumnNames = std::to_array<std::string_view>({
    "Accuracy", "Clear Rate", "Misses", "Score", "Max Combo", "Bad Cuts", "Duration", "Outcome"
});
constexpr auto difficulties = std::to_array<std::string_view>({
    "Easy", "Normal", "Hard", "Expert", "Expert+"
});

template<class Enum, std::size_t Count>
std::string_view enumLabel(Enum value, const std::array<std::string_view, Count>& labels) {
    return labels.at(static_cast<std::size_t>(value));
}

template<class Number>
std::string integerValue(std::optional<Number> value) {
    return value ? std::to_string(*value) : "—";
}

std::string fixed(double value, int precision, bool sign = false) {
    char buffer[48]{};
    std::snprintf(buffer, sizeof(buffer), sign ? "%+.*f" : "%.*f", precision, value);
    return buffer;
}

std::string formatValue(std::optional<double> value, Metric metric, int precision = 1) {
    if (!value)
        return "—";
    if (metric == Metric::Accuracy || metric == Metric::ClearRate)
        return fixed(*value, precision) + "%";
    return fixed(*value, 0);
}

std::string compactAxis(double value, Metric metric) {
    if (metric == Metric::Score && value >= 1000)
        return fixed(value / 1000, 1) + "k";
    return formatValue(value, metric, 1);
}

std::string timeText(std::int64_t ms, const char* format) {
    if (ms <= 0)
        return "—";
    auto seconds = static_cast<std::time_t>(ms / 1000);
    std::tm local{};
    char buffer[40]{};
    if (!localtime_r(&seconds, &local) || !std::strftime(buffer, sizeof(buffer), format, &local))
        return "—";
    return buffer;
}

std::string durationText(std::optional<int> duration) {
    if (!duration)
        return "—";
    const int seconds = *duration / 1000;
    char buffer[24]{};
    std::snprintf(buffer, sizeof(buffer), "%d:%02d", seconds / 60, seconds % 60);
    return buffer;
}

std::string outcomeText(const Attempt& attempt) {
    if (attempt.practice)
        return "Practice";
    switch (attempt.outcome) {
        case Outcome::Cleared: return "Cleared";
        case Outcome::Failed: return "Failed";
        case Outcome::Abandoned: return "Quit";
    }
    return "—";
}

Color outcomeColor(Outcome outcome, bool practice) {
    if (practice)
        return muted;
    switch (outcome) {
        case Outcome::Cleared: return cyan;
        case Outcome::Failed: return red;
        case Outcome::Abandoned: return amber;
    }
    return muted;
}

struct Delta {
    std::string label = "—";
    Color color = muted;
    bool improved = false;
};

Delta deltaText(std::optional<double> current, std::optional<double> baseline, Metric metric) {
    if (!current || !baseline)
        return {};
    bool percent = metric == Metric::Accuracy || metric == Metric::ClearRate;
    double difference = *current - *baseline;
    double rounded = percent ? std::round(difference * 100) / 100.0 : difference;
    if (rounded == 0)
        return {percent ? "0 pp" : "0", muted, false};
    bool improved = metric == Metric::Misses ? rounded < 0 : rounded > 0;
    return {fixed(rounded, percent ? 2 : 0, true) + (percent ? " pp" : ""),
            improved ? green : red, improved};
}

RectTransform* makeRect(Transform* parent, StringW name, Vector2 pos, Vector2 size) {
    auto object = GameObject::New_ctor(name, ArrayW<System::Type*>({i2c::cs_type_of<RectTransform*>()}));
    auto rect = object->GetComponent<RectTransform*>();
    rect->SetParent(parent, false);
    rect->set_anchorMin({0.5f, 0.5f});
    rect->set_anchorMax({0.5f, 0.5f});
    rect->set_pivot({0.5f, 0.5f});
    rect->set_anchoredPosition(pos);
    rect->set_sizeDelta(size);
    return rect;
}

void stretch(RectTransform* rect) {
    rect->set_anchorMin({0, 0});
    rect->set_anchorMax({1, 1});
    rect->set_offsetMin({0, 0});
    rect->set_offsetMax({0, 0});
}

HMUI::ImageView* block(Transform* parent, Color color, Vector2 position,
                       Vector2 size, bool raycast = false) {
    static auto* sprite = [] {
        auto* white = BSML::Lite::TextureToSprite(Texture2D::get_whiteTexture().ptr());
        if (white) Object::DontDestroyOnLoad(white);
        return white;
    }();
    auto image = BSML::Lite::CreateImage(parent, sprite, position, size);
    auto rect = image->get_rectTransform();
    rect->set_anchorMin({0.5f, 0.5f});
    rect->set_anchorMax({0.5f, 0.5f});
    rect->set_pivot({0.5f, 0.5f});
    rect->set_anchoredPosition(position);
    rect->set_sizeDelta(size);
    image->set_color(color);
    image->set_raycastTarget(raycast);
    return image;
}

Text* label(Transform* parent, StringW value, float font, Vector2 pos, Vector2 size,
            Color color = neutral, Align alignment = Align::Center, bool bold = false) {
    size.y = std::max(size.y, font * 1.55f);
    auto text = BSML::Lite::CreateText(parent, value, bold ? TMPro::FontStyles::Bold : TMPro::FontStyles::Normal,
                                      font, pos, size);
    text->set_alignment(alignment);
    text->set_color(color);
    text->set_textWrappingMode(TMPro::TextWrappingModes::NoWrap);
    text->set_overflowMode(TMPro::TextOverflowModes::Ellipsis);
    text->set_raycastTarget(false);
    text->set_richText(false);
    return text;
}

Button* button(Transform* parent, StringW value, Vector2 pos, Vector2 size, std::function<void()> onClick) {
    auto result = BSML::Lite::CreateUIButton(parent, value, pos, size, std::move(onClick));
    if (auto fitter = result->GetComponent<UI::ContentSizeFitter*>())
        fitter->set_enabled(false);
    auto rect = result->GetComponent<RectTransform*>();
    rect->set_anchorMin({0.5f, 0.5f});
    rect->set_anchorMax({0.5f, 0.5f});
    rect->set_anchoredPosition(pos);
    rect->set_sizeDelta(size);
    BSML::Lite::SetButtonTextSize(result, 2.7f);
    return result;
}

void click(HMUI::ImageView* target, std::function<void()> onClick) {
    target->set_raycastTarget(true);
    auto selectable = target->get_gameObject()->AddComponent<Button*>();
    selectable->set_targetGraphic(target);
    selectable->set_onClick(Button::ButtonClickedEvent::New_ctor());
    selectable->get_onClick()->AddListener(custom_types::MakeDelegate<Events::UnityAction*>(std::move(onClick)));
}

void line(Transform* parent, Vector2 from, Vector2 to, float width, Color color) {
    float dx = to.x - from.x;
    float dy = to.y - from.y;
    auto image = block(parent, color, {(from.x + to.x) / 2, (from.y + to.y) / 2}, {std::hypot(dx, dy), width});
    image->get_rectTransform()->set_localRotation(Quaternion::Euler(0, 0, std::atan2(dy, dx) * 57.29578f));
}

std::size_t pageCount(std::size_t count, std::size_t capacity) {
    return std::max<std::size_t>(1, (count + capacity - 1) / capacity);
}

struct Cell {
    std::string label;
    Color color = neutral;
};

Cell tableCell(Column column, const Attempt& attempt, const ComparisonResult& comparison, Metric metric) {
    switch (column) {
        case Column::Date: return {timeText(attempt.endedAtMs, "%b %d %H:%M")};
        case Column::Accuracy: return {formatValue(metricValue(attempt, Metric::Accuracy), Metric::Accuracy)};
        case Column::ClearRate: return {formatValue(metricValue(attempt, Metric::ClearRate), Metric::ClearRate)};
        case Column::Misses: return {integerValue(attempt.misses)};
        case Column::Previous:
        case Column::PersonalBest: {
            const auto& baseline = column == Column::Previous ? comparison.previous : comparison.personalBest;
            auto delta = deltaText(metricValue(attempt, metric), baseline ? metricValue(*baseline, metric) : std::nullopt, metric);
            return {delta.label, delta.color};
        }
        case Column::Outcome: return {outcomeText(attempt), outcomeColor(attempt.outcome, attempt.practice)};
        case Column::Score: return {integerValue(attempt.score)};
        case Column::MaxCombo: return {integerValue(attempt.maxCombo)};
        case Column::BadCuts: return {integerValue(attempt.badCuts)};
        case Column::MissesAndBadCuts:
            return {integerValue(attempt.misses) + " + " + integerValue(attempt.badCuts)};
        case Column::Modifiers: return {attempt.modifiers.empty() ? "None" : attempt.modifiers};
        case Column::Duration: return {durationText(attempt.durationMs)};
    }
    return {"—", muted};
}

class JournalPanel {
public:
    explicit JournalPanel(PlatformLeaderboardViewController* controller);
    void onActivate();
    void select(std::optional<MapKey> selected, std::string songName);

private:
    enum class View { Attempts, Graph, Detail };

    void toggle(bool show);
    void hideLeaderboard(bool hide);
    void render();
    void renderSummary(RectTransform* parent);
    void renderAttempts(RectTransform* parent);
    void renderGraph(RectTransform* parent);
    void renderDetail(RectTransform* parent);
    void selectAttempt(std::string id);
    void renderPager(RectTransform* parent, std::size_t current, std::size_t count,
                     float y, const std::function<void(int)>& change);
    void updateEntries();
    std::optional<ComparisonGroup> displayedGroup() const;

    UnityW<PlatformLeaderboardViewController> controller_;
    UnityW<Button> entry_;
    UnityW<RectTransform> overlay_;
    UnityW<RectTransform> content_;
    std::vector<UnityW<CanvasGroup>> leaderboardMasks_;
    std::optional<MapKey> map_;
    std::string songName_;
    std::string selectedAttempt_;
    std::vector<Attempt> attempts_;
    std::vector<Attempt> visible_;
    std::optional<ComparisonGroup> groupOverride_;
    Settings savedSettings_;
    Settings settings_;
    View view_ = View::Attempts;
    View detailOrigin_ = View::Attempts;
    std::size_t page_ = 0;
    std::size_t columnPage_ = 0;
    std::size_t graphPage_ = 0;
    bool showing_ = true;
};

JournalPanel::JournalPanel(PlatformLeaderboardViewController* controller) : controller_(controller) {
    auto parent = controller->get_rectTransform().ptr();
    entry_ = button(parent, "Beat Journal", {0, 0}, {23, 6}, [this] { toggle(true); });
    auto entryRect = entry_->GetComponent<RectTransform*>();
    entryRect->set_anchorMin({0.80f, 0.90f});
    entryRect->set_anchorMax({0.80f, 0.90f});
    entryRect->set_anchoredPosition({0, 0});

    overlay_ = makeRect(parent, "BeatJournalOverlay", {0, 0}, {0, 0});
    stretch(overlay_.ptr());
    content_ = makeRect(overlay_.ptr(), "BeatJournalContent", {0, 0}, {panelWidth, panelHeight});
    block(content_.ptr(), backdrop, {0, 0}, {panelWidth, panelHeight}, true);
    overlay_->get_gameObject()->SetActive(false);
    entry_->get_gameObject()->SetActive(false);
}

void JournalPanel::onActivate() {
    const auto settings = journal->loadSettings();
    if (settings != savedSettings_) {
        if (settings.separateNoFail != savedSettings_.separateNoFail)
            groupOverride_.reset();
        settings_ = settings;
        savedSettings_ = settings;
        page_ = columnPage_ = graphPage_ = 0;
        if (!settings_.graphEnabled && view_ != View::Attempts)
            view_ = View::Attempts;
    }
    if (showing_ && map_)
        toggle(true);
}

void JournalPanel::updateEntries() {
    attempts_ = map_ ? journal->load(*map_) : std::vector<Attempt>{};
    visible_ = map_ ? query(attempts_, *map_, settings_) : std::vector<Attempt>{};
}

std::optional<ComparisonGroup> JournalPanel::displayedGroup() const {
    if (!settings_.separateNoFail) return std::nullopt;
    return groupOverride_ ? *groupOverride_ : latestComparisonGroup(visible_);
}

void JournalPanel::select(std::optional<MapKey> selected, std::string songName) {
    if (map_ == selected && songName_ == songName)
        return;
    map_ = std::move(selected);
    songName_ = std::move(songName);
    selectedAttempt_.clear();
    groupOverride_.reset();
    view_ = view_ == View::Detail ? detailOrigin_ : view_;
    page_ = graphPage_ = 0;
    entry_->get_gameObject()->SetActive(!showing_ && map_.has_value());
    if (!map_) {
        overlay_->get_gameObject()->SetActive(false);
        hideLeaderboard(false);
        return;
    }
    if (showing_ && controller_->get_isInViewControllerHierarchy())
        toggle(true);
}

void JournalPanel::hideLeaderboard(bool hide) {
    if (hide) {
        auto* parent = controller_->get_rectTransform().ptr();
        for (int index = 0; index < parent->get_childCount(); ++index) {
            auto* child = parent->GetChild(index).ptr();
            if (child == overlay_.ptr() || child == entry_->get_transform().ptr())
                continue;
            const bool masked = std::ranges::any_of(leaderboardMasks_, [child](UnityW<CanvasGroup> mask) {
                return mask && mask->get_transform().ptr() == child;
            });
            if (!masked) {
                if (auto* mask = child->get_gameObject()->AddComponent<CanvasGroup*>())
                    leaderboardMasks_.push_back(mask);
            }
        }
        std::erase_if(leaderboardMasks_, [](const auto& mask) { return !mask; });
    }
    for (auto& mask : leaderboardMasks_) {
        if (!mask) continue;
        mask->set_alpha(hide ? 0.0f : 1.0f);
        mask->set_blocksRaycasts(!hide);
        mask->set_interactable(!hide);
    }
}

void JournalPanel::toggle(bool show) {
    showing_ = show;
    const bool displayJournal = show && map_.has_value();
    hideLeaderboard(displayJournal);
    overlay_->get_gameObject()->SetActive(displayJournal);
    entry_->get_gameObject()->SetActive(!show && map_.has_value());
    if (!show || !map_)
        return;
    updateEntries();
    auto rect = controller_->get_rectTransform()->get_rect();
    float scale = std::min(rect.width / panelWidth, rect.height / panelHeight);
    if (scale <= 0)
        scale = 1;
    scale = std::min(scale, 1.15f);
    content_->set_localScale({scale, scale, scale});
    render();
}

void JournalPanel::render() {
    if (auto previous = content_->Find("BeatJournalPage")) {
        auto* object = previous->get_gameObject().ptr();
        object->SetActive(false);
        previous->SetParent(nullptr, false);
        Object::Destroy(object);
    }
    auto* parent = makeRect(content_.ptr(), "BeatJournalPage", {0, 0}, {panelWidth, panelHeight});
    block(parent, card, {0, 26.2f}, {panelWidth - 1.0f, 8.2f});
    label(parent, "Beat Journal", 4.6f, {-12, 26.4f}, {41, 6}, neutral, Align::Left, true);
    button(parent, "Leaderboard", {23, 26.3f}, {21, 5.6f}, [this] { toggle(false); });

    std::string subtitle = songName_;
    if (map_) {
        if (!subtitle.empty())
            subtitle += "  /  ";
        subtitle += map_->characteristic;
        if (map_->difficulty >= 0 && static_cast<std::size_t>(map_->difficulty) < difficulties.size())
            subtitle += "  ·  " + std::string(difficulties[map_->difficulty]);
    }
    const auto group = displayedGroup();
    const auto other = group == ComparisonGroup::Standard ? ComparisonGroup::NoFail : ComparisonGroup::Standard;
    const auto hasGroup = [this](ComparisonGroup candidate) {
        return std::ranges::any_of(visible_, [candidate](const Attempt& attempt) {
            return comparisonGroup(attempt) == candidate;
        });
    };
    const bool hasOtherGroup = group && view_ != View::Detail && hasGroup(other);
    const bool showGroup = view_ != View::Detail && (group == ComparisonGroup::NoFail || hasOtherGroup);
    const float subtitleWidth = showGroup ? 48.0f : 66.0f;
    label(parent, subtitle, 2.6f, {-33 + subtitleWidth / 2, 21.1f}, {subtitleWidth, 4.5f}, muted, Align::Left);
    if (showGroup) {
        const auto name = enumLabel(*group, groupNames);
        if (hasOtherGroup) {
            button(parent, name, {25, 20.9f}, {16, 4.3f}, [this, other] {
                groupOverride_ = other;
                graphPage_ = 0;
                render();
            });
        } else {
            label(parent, name, 2.5f, {25, 21.1f}, {16, 4.3f}, amber);
        }
    }
    if (view_ == View::Detail) {
        renderDetail(parent);
        return;
    }
    renderSummary(parent);
    if (settings_.graphEnabled) {
        auto attempts = button(parent, "Attempts", {-23, 7.2f}, {20, 5.2f}, [this] {
            view_ = View::Attempts;
            render();
        });
        auto graphButton = button(parent, "Progress", {-2, 7.2f}, {20, 5.2f}, [this] {
            view_ = View::Graph;
            render();
        });
        attempts->set_interactable(view_ != View::Attempts);
        graphButton->set_interactable(view_ != View::Graph);
    }
    if (view_ == View::Graph && settings_.graphEnabled)
        renderGraph(parent);
    else
        renderAttempts(parent);
}

void JournalPanel::renderSummary(RectTransform* parent) {
    auto summary = summarize(visible_, displayedGroup());
    std::vector<std::pair<std::string_view, std::string>> cards;
    if (settings_.showBestAccuracy)
        cards.emplace_back("Best Accuracy", formatValue(summary.bestAccuracy, Metric::Accuracy, 2));
    if (settings_.showBestClearRate)
        cards.emplace_back("Best Clear Rate", formatValue(summary.bestClearRate, Metric::ClearRate, 2));
    if (settings_.showTotalAttempts)
        cards.emplace_back("Total Attempts", std::to_string(summary.total));
    if (cards.empty())
        return;
    const float width = 66.0f / cards.size();
    for (std::size_t index = 0; index < cards.size(); ++index) {
        const float x = -33 + width * (index + 0.5f);
        block(parent, card, {x, 14.7f}, {width - 0.8f, 8});
        label(parent, cards[index].first, 2.2f, {x, 16.7f}, {width - 2, 3.2f}, muted);
        label(parent, cards[index].second, 3.2f, {x, 13.2f}, {width - 2, 3.8f}, cyan, Align::Center, true);
    }
}

void JournalPanel::renderPager(RectTransform* parent, std::size_t current, std::size_t count, float y,
                               const std::function<void(int)>& change) {
    if (count <= 1)
        return;
    auto previous = button(parent, "‹", {-15, y}, {8.5f, 4.8f}, [change] { change(-1); });
    auto next = button(parent, "›", {15, y}, {8.5f, 4.8f}, [change] { change(1); });
    previous->set_interactable(current > 0);
    next->set_interactable(current + 1 < count);
    label(parent, std::to_string(current + 1) + " / " + std::to_string(count), 2.7f, {0, y}, {20, 5}, muted);
}

void JournalPanel::renderAttempts(RectTransform* parent) {
    std::string sort = std::string(enumLabel(settings_.sort, sorts));
    if (settings_.sort == Sort::BestMetric)
        sort = "Best " + std::string(enumLabel(settings_.sortColumn, columnHeaders));
    button(parent, sort, {21.8f, 7.2f}, {22.4f, 5.2f}, [this] {
        settings_.sort = static_cast<Sort>((static_cast<int>(settings_.sort) + 1) % sorts.size());
        visible_ = query(attempts_, *map_, settings_);
        page_ = 0;
        render();
    });

    if (visible_.empty()) {
        label(parent, attempts_.empty() ? "No attempts yet" : "No attempts match your filters",
              3.9f, {0, -9.5f}, {64, 7}, neutral, Align::Center, true);
        if (attempts_.empty())
            label(parent, "Play this difficulty to start its journal.", 2.7f, {0, -15}, {63, 5}, muted);
        return;
    }

    const auto rowPages = pageCount(visible_.size(), rowsPerPage);
    const auto colPages = pageCount(settings_.columns.size(), columnsPerPage);
    page_ = std::min(page_, rowPages - 1);
    columnPage_ = std::min(columnPage_, colPages - 1);
    const auto columnStart = std::min(columnPage_ * columnsPerPage, settings_.columns.size());
    auto columns = std::span(settings_.columns).subspan(columnStart, std::min(columnsPerPage, settings_.columns.size() - columnStart));
    const bool hasDate = std::find(columns.begin(), columns.end(), Column::Date) != columns.end();
    const float width = 64.0f / std::max<std::size_t>(1, columns.size());
    const float dateBonus = hasDate && columns.size() > 1 ? std::min(2.4f, width * 0.15f) : 0.0f;
    std::vector<std::pair<float, float>> cells;
    float left = -31.5f;
    for (std::size_t col = 0; col < columns.size(); ++col) {
        auto column = columns[col];
        const float extra = column == Column::Date ? dateBonus : -dateBonus / std::max<std::size_t>(1, columns.size() - 1);
        const float w = width + extra;
        const float x = left + w / 2;
        cells.emplace_back(x, w);
        left += w;
        label(parent, enumLabel(column, columnHeaders), 2.4f, {x, 1.5f}, {w - 0.5f, 4.5f}, muted);
    }

    const auto first = page_ * rowsPerPage;
    for (std::size_t row = 0; row < rowsPerPage && first + row < visible_.size(); ++row) {
        const auto& attempt = visible_[first + row];
        const auto y = -2.7f - 4.2f * row;
        auto rowImage = block(parent, row % 2 == 0 ? card : alternate, {0, y}, {66, 4});
        click(rowImage, [this, id = attempt.id] { selectAttempt(id); });
        block(parent, outcomeColor(attempt.outcome, attempt.practice), {-32.6f, y}, {0.65f, 3.7f});
        std::optional<ComparisonResult> comparison;
        for (std::size_t col = 0; col < columns.size(); ++col) {
            const auto column = columns[col];
            if (!comparison && (column == Column::Previous || column == Column::PersonalBest))
                comparison = compare(attempts_, attempt, settings_.comparisonMetric, settings_.separateNoFail);
            auto value = tableCell(column, attempt, comparison.value_or(ComparisonResult{}), settings_.comparisonMetric);
            auto [x, w] = cells[col];
            label(parent, value.label, column == Column::Date ? 2.25f : 2.5f, {x, y}, {w - 0.5f, 4}, value.color);
        }
        if (columns.empty())
            label(parent, timeText(attempt.endedAtMs, "%b %d %H:%M") + "  " + outcomeText(attempt),
                  2.8f, {0, y}, {62, 4});
    }

    renderPager(parent, page_, rowPages, -28.1f, [this](int delta) {
        page_ = static_cast<std::size_t>(static_cast<int>(page_) + delta);
        render();
    });
    if (colPages > 1)
        button(parent, "Columns " + std::to_string(columnPage_ + 1) + "/" + std::to_string(colPages),
               {24, -28.1f}, {18, 4.8f}, [this, colPages] { columnPage_ = (columnPage_ + 1) % colPages; render(); });
}

void JournalPanel::renderGraph(RectTransform* parent) {
    auto selectedMetric = settings_.graphMetric;
    button(parent, enumLabel(selectedMetric, metrics), {17.7f, 7.2f}, {17.4f, 5.2f}, [this] {
        settings_.graphMetric = static_cast<Metric>((static_cast<int>(settings_.graphMetric) + 1) % metrics.size());
        render();
    });
    button(parent, enumLabel(settings_.range, ranges), {29.9f, 1.1f}, {11.8f, 4.7f}, [this] {
        settings_.range = static_cast<Range>((static_cast<int>(settings_.range) + 1) % ranges.size());
        graphPage_ = 0;
        render();
    });

    const auto data = graph(visible_, settings_, displayedGroup());
    const auto count = pageCount(data.points.size(), pointsPerPage);
    graphPage_ = std::min(graphPage_, count - 1);
    const auto end = data.points.size() - graphPage_ * pointsPerPage;
    const auto start = end > pointsPerPage ? end - pointsPerPage : 0;
    const auto points = std::span(data.points).subspan(start, end - start);
    if (points.empty() || std::none_of(points.begin(), points.end(), [](const GraphPoint& point) { return point.value.has_value(); })) {
        label(parent, "No comparable clears for " + std::string(enumLabel(selectedMetric, metrics)), 3.2f,
              {0, -10}, {66, 9}, muted);
        renderPager(parent, count - graphPage_ - 1, count, -28.1f, [this](int delta) {
            graphPage_ = static_cast<std::size_t>(static_cast<int>(graphPage_) - delta);
            render();
        });
        return;
    }

    const bool percent = selectedMetric == Metric::Accuracy || selectedMetric == Metric::ClearRate;
    double low = data.personalBest.value_or(*std::find_if(points.begin(), points.end(), [](const GraphPoint& p) {
        return p.value.has_value();
    })->value);
    double high = low;
    for (const auto& point : points) {
        if (!point.value)
            continue;
        low = std::min(low, *point.value);
        high = std::max(high, *point.value);
    }
    double padding = std::max((high - low) * 0.08, selectedMetric == Metric::Score ? 1.0 : 0.5);
    low = std::max(0.0, low - padding);
    high = percent && high <= 100 ? std::min(100.0, high + padding) : high + padding;

    constexpr float left = -20.7f;
    constexpr float right = 31.1f;
    constexpr float top = -3.7f;
    constexpr float bottom = -21.3f;
    auto mapValue = [low, high](double value) { return bottom + (top - bottom) * static_cast<float>((value - low) / (high - low)); };

    block(parent, alternate, {(left + right) / 2, (top + bottom) / 2}, {right - left, top - bottom});
    for (double portion : {0.0, 0.5, 1.0}) {
        auto value = low + (high - low) * portion;
        const auto y = mapValue(value);
        line(parent, {left, y}, {right, y}, 0.2f, grid);
        label(parent, compactAxis(value, selectedMetric), 2.25f, {-27.2f, y}, {10.5f, 3.5f}, muted, Align::Right);
    }
    if (data.personalBest) {
        const auto y = mapValue(*data.personalBest);
        line(parent, {left, y}, {right, y}, 0.32f, amber);
        label(parent, "PB " + formatValue(data.personalBest, selectedMetric), 2.35f, {-13, 1.1f}, {37, 4.5f}, amber, Align::Left);
    }

    const float spacing = points.size() > 1 ? (right - left) / (points.size() - 1) : 0;
    std::optional<Vector2> lastPoint;
    std::vector<std::pair<std::size_t, Vector2>> plotted;
    for (std::size_t index = 0; index < points.size(); ++index) {
        if (!points[index].value) {
            lastPoint.reset();
            continue;
        }
        Vector2 position{points.size() == 1 ? (left + right) / 2 : left + spacing * index,
                         mapValue(*points[index].value)};
        if (lastPoint)
            line(parent, *lastPoint, position, 0.28f, cyan);
        plotted.emplace_back(index, position);
        lastPoint = position;
    }
    for (const auto& [index, position] : plotted) {
        const auto& point = points[index];
        block(parent, outcomeColor(point.outcome, point.practice), position, {1.35f, 1.35f});
        auto hit = block(parent, {1, 1, 1, 0.005f}, position,
                         {spacing == 0 ? 5.0f : std::clamp(spacing, 1.1f, 4.9f), 4.9f});
        click(hit, [this, id = point.attemptId] { selectAttempt(id); });
    }
    label(parent, timeText(points.front().endedAtMs, "%b %d"), 2.25f, {left + 5, -23.7f}, {10, 3.8f}, muted, Align::Left);
    label(parent, timeText(points.back().endedAtMs, "%b %d"), 2.25f, {right - 5, -23.7f}, {10, 3.8f}, muted, Align::Right);
    renderPager(parent, count - graphPage_ - 1, count, -28.1f, [this](int delta) {
        graphPage_ = static_cast<std::size_t>(static_cast<int>(graphPage_) - delta);
        render();
    });
}

void JournalPanel::selectAttempt(std::string id) {
    selectedAttempt_ = std::move(id);
    detailOrigin_ = view_;
    view_ = View::Detail;
    render();
}

void JournalPanel::renderDetail(RectTransform* parent) {
    button(parent, detailOrigin_ == View::Attempts ? "‹ Attempts" : "‹ Progress", {-23.2f, 15}, {19.5f, 5.3f}, [this] {
        view_ = detailOrigin_;
        render();
    });
    const auto found = std::find_if(attempts_.begin(), attempts_.end(), [this](const Attempt& attempt) {
        return attempt.id == selectedAttempt_;
    });
    if (found == attempts_.end()) {
        label(parent, "Attempt unavailable", 3.5f, {0, -5}, {62, 8});
        return;
    }
    const auto& attempt = *found;
    label(parent, timeText(attempt.endedAtMs, "%d %b %Y  %H:%M"), 2.6f, {11.5f, 15}, {42, 5},
          muted, Align::Right);
    const auto type = outcomeText(attempt);
    const auto fc = attempt.fullCombo && *attempt.fullCombo ? "  ·  Full Combo" : "";
    const auto rank = attempt.rank.empty() ? "" : "  ·  Rank " + attempt.rank;
    label(parent, type + fc + rank, 3.1f, {0, 10.2f}, {63, 5}, outcomeColor(attempt.outcome, attempt.practice));

    const std::array<std::pair<std::string_view, std::string>, 12> fields{{
        {"Accuracy", formatValue(metricValue(attempt, Metric::Accuracy), Metric::Accuracy, 2)},
        {"Clear Rate", formatValue(metricValue(attempt, Metric::ClearRate), Metric::ClearRate, 2)},
        {"Score", integerValue(attempt.score)},
        {"Left Accuracy", formatValue(attempt.leftAccuracy, Metric::Accuracy, 2)},
        {"Right Accuracy", formatValue(attempt.rightAccuracy, Metric::Accuracy, 2)},
        {"Raw / Max", integerValue(attempt.rawScore) + " / " + integerValue(attempt.maxScore)},
        {"Misses", integerValue(attempt.misses)},
        {"Bad Cuts", integerValue(attempt.badCuts)},
        {"Max Combo", integerValue(attempt.maxCombo)},
        {"Notes Cut", integerValue(attempt.cutNotes) + " / " + integerValue(attempt.totalNotes)},
        {"Map Progress", formatValue(attempt.progress, Metric::ClearRate, 1)},
        {"Duration", durationText(attempt.durationMs)}
    }};
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const float x = -22 + 22 * static_cast<int>(index % 3);
        const float y = 4.9f - 6.1f * static_cast<int>(index / 3);
        block(parent, index / 3 % 2 == 0 ? card : alternate, {x, y}, {21.4f, 5.7f});
        label(parent, fields[index].first, 1.9f, {x, y + 1.25f}, {20.6f, 2.6f}, muted);
        label(parent, fields[index].second, 2.45f, {x, y - 1.07f}, {20.6f, 2.7f}, neutral);
    }
    label(parent, "Mods  " + (attempt.modifiers.empty() ? std::string("None") : attempt.modifiers),
          2.35f, {0, -18.6f}, {65, 4}, muted, Align::Left);

    auto comparison = compare(attempts_, attempt, settings_.comparisonMetric, settings_.separateNoFail);
    const auto value = metricValue(attempt, settings_.comparisonMetric);
    auto metric = settings_.comparisonMetric;
    const auto previous = deltaText(value, comparison.previous ? metricValue(*comparison.previous, metric) : std::nullopt, metric);
    const auto pb = deltaText(value, comparison.personalBest ? metricValue(*comparison.personalBest, metric) : std::nullopt, metric);
    label(parent, enumLabel(metric, metrics), 2.25f, {-25, -25.5f}, {15.5f, 4.5f}, muted, Align::Left);
    label(parent, "Prev " + previous.label, 2.5f, {-6.5f, -25.5f}, {19, 4.5f}, previous.color);
    label(parent, "PB " + pb.label, 2.5f, {14, -25.5f}, {20, 4.5f}, pb.color);
}

} // namespace
} // namespace beat_journal

namespace beat_journal {
namespace {

std::unordered_map<PlatformLeaderboardViewController*, std::unique_ptr<JournalPanel>> panels;
std::unordered_map<ResultsViewController*, UnityW<RectTransform>> resultCards;
UnityW<SoloFreePlayFlowCoordinator> activeSolo = nullptr;

void syncSelection(SoloFreePlayFlowCoordinator* solo, BeatmapKey key) {
    if (!solo || !solo->_platformLeaderboardViewController)
        return;
    auto found = panels.find(solo->_platformLeaderboardViewController.ptr());
    if (found == panels.end())
        return;

    auto* level = solo->get_selectedBeatmapLevel();
    if (!key.IsValid() || !level || level->levelID != key.levelId) {
        found->second->select(std::nullopt, {});
        return;
    }
    const auto name = level->songName;
    found->second->select(makeMapKey(key, level), name ? static_cast<std::string>(name) : std::string{});
}

MAKE_HOOK_MATCH(BJ_LeaderboardActivated, &PlatformLeaderboardViewController::DidActivate, void,
                PlatformLeaderboardViewController* self, bool firstActivation, bool addedToHierarchy, bool screenSystemEnabling) {
    BJ_LeaderboardActivated(self, firstActivation, addedToHierarchy, screenSystemEnabling);
    auto [found, inserted] = panels.try_emplace(self);
    if (inserted)
        found->second = std::make_unique<JournalPanel>(self);
    if (activeSolo && activeSolo->_platformLeaderboardViewController.ptr() == self)
        syncSelection(activeSolo.ptr(), activeSolo->get_selectedBeatmapKey());
    found->second->onActivate();
}

MAKE_HOOK_MATCH(BJ_LeaderboardDestroyed, &PlatformLeaderboardViewController::OnDestroy, void,
                PlatformLeaderboardViewController* self) {
    panels.erase(self);
    BJ_LeaderboardDestroyed(self);
}

MAKE_HOOK_MATCH(BJ_SoloActivated, &SoloFreePlayFlowCoordinator::SinglePlayerLevelSelectionFlowCoordinatorDidActivate,
                void, SoloFreePlayFlowCoordinator* self, bool firstActivation, bool addedToHierarchy) {
    activeSolo = self;
    BJ_SoloActivated(self, firstActivation, addedToHierarchy);
    syncSelection(self, self->get_selectedBeatmapKey());
}

MAKE_HOOK_MATCH(BJ_SoloDeactivated, &SoloFreePlayFlowCoordinator::SinglePlayerLevelSelectionFlowCoordinatorDidDeactivate,
                void, SoloFreePlayFlowCoordinator* self, bool removedFromHierarchy) {
    if (activeSolo && activeSolo.ptr() == self) {
        if (const auto panel = panels.find(self->_platformLeaderboardViewController.ptr()); panel != panels.end())
            panel->second->select(std::nullopt, {});
        activeSolo = nullptr;
    }
    BJ_SoloDeactivated(self, removedFromHierarchy);
}

MAKE_HOOK_MATCH(BJ_SelectionChanged, &SinglePlayerLevelSelectionFlowCoordinator::SelectionDidChange, void,
                SinglePlayerLevelSelectionFlowCoordinator* self, BeatmapLevelPack* pack, by_ref<BeatmapKey const> key) {
    BJ_SelectionChanged(self, pack, key);
    if (activeSolo && static_cast<SinglePlayerLevelSelectionFlowCoordinator*>(activeSolo.ptr()) == self)
        syncSelection(activeSolo.ptr(), *key);
}

Delta relativeDelta(const Attempt& attempt, const std::optional<Attempt>& other, Metric metric) {
    return deltaText(metricValue(attempt, metric), other ? metricValue(*other, metric) : std::nullopt, metric);
}

void removeResultsCard(ResultsViewController* controller) {
    const auto entry = resultCards.find(controller);
    if (entry == resultCards.end()) return;
    if (auto root = entry->second) {
        root->get_gameObject()->SetActive(false);
        Object::Destroy(root->get_gameObject());
    }
    resultCards.erase(entry);
}

RectTransform* addResultsCard(ResultsViewController* controller, float height) {
    Canvas::ForceUpdateCanvases();
    auto* parent = controller->get_rectTransform().ptr();
    auto view = parent->get_rect();
    constexpr float width = 80.0f;
    constexpr float sideOffset = 18.0f;
    constexpr float forwardOffset = 20.0f;
    constexpr float inwardYaw = 38.0f;
    const auto position = parent->TransformPoint(view.get_xMax() + sideOffset, view.get_center().y, -forwardOffset);
    // Keep result graphics outside both the stock screen and BSML's masked floating screens.
    auto* object = GameObject::New_ctor("BeatJournalResults",
        ArrayW<System::Type*>({i2c::cs_type_of<RectTransform*>(), i2c::cs_type_of<Canvas*>()}));
    object->set_layer(parent->get_gameObject()->get_layer());
    auto* canvas = object->GetComponent<Canvas*>();
    canvas->set_renderMode(RenderMode::WorldSpace);
    canvas->set_additionalShaderChannels(AdditionalCanvasShaderChannels::TexCoord1);
    auto* root = object->GetComponent<RectTransform*>();
    root->set_pivot({0.5f, 0.5f});
    root->set_sizeDelta({width, height});
    root->set_position(position);
    root->set_rotation(Quaternion::op_Multiply(parent->get_rotation(), Quaternion::Euler(0, inwardYaw, 0)));
    root->set_localScale(parent->get_lossyScale());

    auto* scaler = object->AddComponent<UI::CanvasScaler*>();
    scaler->set_dynamicPixelsPerUnit(3.44f);
    scaler->set_referencePixelsPerUnit(10.0f);
    resultCards[controller] = root;

    auto backgroundObject = makeRect(root, "Background", {}, {width, height})->get_gameObject();
    backgroundObject->set_layer(object->get_layer());
    auto* background = backgroundObject->AddComponent<UI::Image*>();
    background->set_color(backdrop);
    background->set_maskable(false);
    background->set_raycastTarget(false);
    return root;
}

void resultLabel(RectTransform* parent, StringW value, float size, Vector2 position, Vector2 bounds, Color color,
                 bool bold = false) {
    auto* rect = makeRect(parent, "ResultText", position, bounds);
    auto object = rect->get_gameObject();
    object->set_layer(parent->get_gameObject()->get_layer());
    auto* text = object->AddComponent<TMPro::TextMeshProUGUI*>();
    text->set_font(BSML::Helpers::GetMainTextFont());
    text->set_fontStyle(bold ? TMPro::FontStyles::Bold : TMPro::FontStyles::Normal);
    text->set_fontSize(size);
    text->set_alignment(Align::Center);
    text->set_color(color);
    text->set_overflowMode(TMPro::TextOverflowModes::Overflow);
    text->set_textWrappingMode(TMPro::TextWrappingModes::NoWrap);
    text->set_richText(false);
    text->set_maskable(false);
    text->set_raycastTarget(false);
    text->set_text(value);
}

void renderResults(ResultsViewController* controller) {
    std::erase_if(resultCards, [](const auto& card) { return !card.second; });
    removeResultsCard(controller);

    const auto settings = journal->loadSettings();
    const auto* attempt = latestResultsFor(controller->_levelCompletionResults);
    if (!settings.enhancedResults || !attempt)
        return;

    const auto& comparisons = latestComparison();
    const bool showComparison = comparisons.previous.has_value();
    const float height = showComparison ? 81.0f : 54.0f;
    auto* root = addResultsCard(controller, height);
    const float width = root->get_rect().width;
    const auto metric = settings.comparisonMetric;
    const auto previous = relativeDelta(*attempt, comparisons.previous, metric);
    const auto personalBest = relativeDelta(*attempt, comparisons.personalBest, metric);
    const auto group = comparisonGroup(*attempt);
    const auto value = metricValue(*attempt, metric);
    const auto best = comparisons.personalBest ? metricValue(*comparisons.personalBest, metric) : std::nullopt;
    const bool newBest = group && value && (!best || (metric == Metric::Misses ? *value < *best : *value > *best));

    const float top = height / 2;
    const float columnWidth = (width - 6.0f) / 3.0f;
    const auto stat = [&](std::string_view name, StringW value, int row, int column, float fontSize = 4.6f) {
        const float x = column * columnWidth;
        const float y = top - 13.0f - row * 13.0f;
        resultLabel(root, name, 3.25f, {x, y}, {columnWidth - 1, 5}, muted);
        resultLabel(root, value, fontSize, {x, y - 5.7f}, {columnWidth - 1, 8}, neutral, true);
    };
    const bool cleared = attempt->outcome == Outcome::Cleared;
    resultLabel(root, "Beat Journal", 4.5f, {-width / 4, top - 5.5f}, {width / 2 - 3, 7}, neutral, true);
    resultLabel(root, newBest ? "New Personal Best" : outcomeText(*attempt), 3.25f,
                {width / 4, top - 5.5f}, {width / 2 - 3, 6}, newBest ? amber : outcomeColor(attempt->outcome, attempt->practice));
    stat("Accuracy", formatValue(metricValue(*attempt, Metric::Accuracy), Metric::Accuracy, 2), 0, -1, 5.1f);
    stat("Clear Rate", formatValue(metricValue(*attempt, Metric::ClearRate), Metric::ClearRate, 2), 0, 0, 5.1f);
    stat("Misses", integerValue(attempt->misses), 0, 1, 5.1f);
    stat("Notes Cut", integerValue(attempt->cutNotes) + "/" + integerValue(attempt->totalNotes), 1, -1, 4.1f);
    stat("Bad Cuts", integerValue(attempt->badCuts), 1, 0);
    stat("Max Combo", integerValue(attempt->maxCombo), 1, 1);
    stat("Score", integerValue(attempt->score), 2, -1, 4.1f);
    if (cleared)
        stat("Rank", attempt->rank.empty() ? "—" : attempt->rank, 2, 0);
    else
        stat("Progress", formatValue(attempt->progress, Metric::ClearRate, 1), 2, 0);
    stat("Full Combo", attempt->fullCombo ? (*attempt->fullCombo ? "Yes" : "No") : "—", 2, 1);

    if (showComparison) {
        std::string context = std::string(enumLabel(metric, metrics));
        if (settings.separateNoFail && group == ComparisonGroup::NoFail)
            context += " · No Fail";
        resultLabel(root, context, 3.4f, {0, top - 53.0f}, {width - 6, 5}, muted);
        resultLabel(root, "Previous  " + previous.label, 3.75f,
                    {-width / 4, top - 59.0f}, {width / 2 - 4, 6}, previous.color);
        resultLabel(root, "Best  " + personalBest.label, 3.75f,
                    {width / 4, top - 59.0f}, {width / 2 - 4, 6}, personalBest.color);

        const auto& last = *comparisons.previous;
        const auto number = [](std::optional<int> value) -> std::optional<double> {
            return value ? std::optional<double>(*value) : std::nullopt;
        };
        const auto cuts = deltaText(number(attempt->cutNotes), number(last.cutNotes), Metric::Score);
        const auto misses = relativeDelta(*attempt, comparisons.previous, Metric::Misses);
        const auto combo = deltaText(number(attempt->maxCombo), number(last.maxCombo), Metric::Score);
        resultLabel(root, "Since previous run", 3.2f, {0, top - 67.0f}, {width - 6, 5}, muted);
        resultLabel(root, "Cuts " + cuts.label, 3.5f, {-columnWidth, top - 74.0f}, {columnWidth - 1, 6}, cuts.color);
        resultLabel(root, "Misses " + misses.label, 3.5f, {0, top - 74.0f}, {columnWidth - 1, 6}, misses.color);
        resultLabel(root, "Combo " + combo.label, 3.5f, {columnWidth, top - 74.0f}, {columnWidth - 1, 6}, combo.color);
    }

    auto bounds = root->get_rect();
    const auto position = root->get_position();
    logger.info("Rendered right-side results (outcome {}, comparison {}, PB {}, size {} x {}, position {}, {}, {})",
                static_cast<int>(attempt->outcome), showComparison, newBest, bounds.width, bounds.height,
                position.x, position.y, position.z);
}

MAKE_HOOK_MATCH(BJ_ResultsActivated, &ResultsViewController::DidActivate, void, ResultsViewController* self,
                bool firstActivation, bool addedToHierarchy, bool screenSystemEnabling) {
    BJ_ResultsActivated(self, firstActivation, addedToHierarchy, screenSystemEnabling);
    renderResults(self);
}

MAKE_HOOK_MATCH(BJ_ResultsDeactivated, &ResultsViewController::DidDeactivate, void, ResultsViewController* self,
                bool removedFromHierarchy, bool screenSystemDisabling) {
    removeResultsCard(self);
    BJ_ResultsDeactivated(self, removedFromHierarchy, screenSystemDisabling);
}

using SharedSettings = std::shared_ptr<Settings>;

void saveSettings(const Settings& settings) {
    if (!journal->saveSettings(settings))
        logger.error("Could not save Beat Journal settings");
}

class SettingsRows {
public:
    SettingsRows(Transform* pane, float x = 0, float width = 60) : pane_(pane), x_(x), width_(width) {}

    void add(std::string name, std::function<std::string()> value, std::function<void()> change) {
        const float y = 10.0f - 6.0f * row_++;
        const float valueWidth = width_ * 0.38f;
        label(pane_, name, 2.7f, {x_ - valueWidth / 2, y}, {width_ - valueWidth - 2, 5}, neutral, Align::Left);
        auto display = [value] { return value(); };
        auto control = std::make_shared<UnityW<Button>>();
        *control = button(pane_, display(), {x_ + (width_ - valueWidth) / 2, y},
                          {valueWidth, 4.9f}, [control, display, change] {
            change();
            BSML::Lite::SetButtonText(control->ptr(), display());
        });
    }

    void toggle(std::string name, const SharedSettings& settings, bool Settings::*member) {
        add(std::move(name), [settings, member] { return (*settings).*member ? "On" : "Off"; },
            [settings, member] {
                (*settings).*member = !((*settings).*member);
                saveSettings(*settings);
            });
    }

    template<class Enum, std::size_t Size>
    void choices(std::string name, const SharedSettings& settings, Enum Settings::*member,
                 const std::array<std::string_view, Size>& names) {
        add(std::move(name), [settings, member, names] {
            return std::string(enumLabel((*settings).*member, names));
        }, [settings, member] {
            (*settings).*member = static_cast<Enum>((static_cast<std::size_t>((*settings).*member) + 1) % Size);
            saveSettings(*settings);
        });
    }

private:
    Transform* pane_;
    float x_;
    float width_;
    int row_ = 0;
};

std::function<void()> buildColumnOrder(RectTransform* pane, const SharedSettings& settings) {
    auto active = std::make_shared<std::size_t>(0);
    auto* selection = label(pane, "", 3.8f, {0, 7}, {61, 6}, neutral);
    auto* preview = label(pane, "", 2.65f, {0, -12.5f}, {96, 12}, muted);
    const auto refresh = [settings, active, selection, preview] {
        const auto& columns = settings->columns;
        if (columns.empty()) {
            selection->set_text("No columns enabled");
            preview->set_text("");
            return;
        }
        *active = std::min(*active, columns.size() - 1);
        selection->set_text(std::to_string(*active + 1) + " / " + std::to_string(columns.size()) + "   "
                            + std::string(enumLabel(columns[*active], columnNames)));
        std::string order;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            if (i > 0) order += i % 4 == 0 ? "\n" : "   /   ";
            order += enumLabel(columns[i], columnHeaders);
        }
        preview->set_text(order);
    };
    const auto step = [settings, active, refresh](int direction, bool reorder) {
        auto& columns = settings->columns;
        const auto next = static_cast<int>(*active) + direction;
        if (next < 0 || static_cast<std::size_t>(next) >= columns.size()) return;
        if (reorder) {
            std::swap(columns[*active], columns[next]);
            saveSettings(*settings);
        }
        *active = static_cast<std::size_t>(next);
        refresh();
    };
    button(pane, "<", {-31, 7}, {10, 5}, [step] { step(-1, false); });
    button(pane, ">", {31, 7}, {10, 5}, [step] { step(1, false); });
    button(pane, "Move left", {-17, 0}, {27, 5}, [step] { step(-1, true); });
    button(pane, "Move right", {17, 0}, {27, 5}, [step] { step(1, true); });
    return refresh;
}

void buildSettingsContent(RectTransform* owner) {
    auto* root = makeRect(owner, "BeatJournalSettings", {0, 0}, {104, 58});
    auto settings = std::make_shared<Settings>(journal->loadSettings());
    label(root, "Beat Journal", 5, {0, 27}, {87, 7}, neutral, Align::Center, true);
    constexpr auto names = std::to_array<std::string_view>({"History", "Summary", "Columns", "Order", "Progress"});
    std::array<RectTransform*, names.size()> panes{};
    for (auto& pane : panes)
        pane = makeRect(root, "BeatJournalSettingsPage", {0, 0}, {72, 52});
    const auto refreshOrder = buildColumnOrder(panes[3], settings);
    for (std::size_t i = 0; i < panes.size(); ++i) {
        button(root, names[i], {-29.0f + 14.5f * i, 19.5f}, {14.2f, 5.0f}, [panes, i, refreshOrder] {
            for (std::size_t index = 0; index < panes.size(); ++index)
                panes[index]->get_gameObject()->SetActive(index == i);
            if (i == 3) refreshOrder();
        });
        panes[i]->get_gameObject()->SetActive(i == 0);
    }

    SettingsRows history(panes[0]);
    history.toggle("Separate No Fail", settings, &Settings::separateNoFail);
    history.toggle("Show Failed Attempts", settings, &Settings::showFailed);
    history.toggle("Show Quit Attempts", settings, &Settings::showAbandoned);
    history.toggle("Show Practice Attempts", settings, &Settings::showPractice);
    history.choices("Compare By", settings, &Settings::comparisonMetric, metrics);
    history.choices("Default Sort", settings, &Settings::sort, sorts);

    SettingsRows summary(panes[1]);
    summary.toggle("Best Accuracy", settings, &Settings::showBestAccuracy);
    summary.toggle("Best Clear Rate", settings, &Settings::showBestClearRate);
    summary.toggle("Total Attempts", settings, &Settings::showTotalAttempts);
    summary.toggle("Enhance Results", settings, &Settings::enhancedResults);
    auto combined = [settings] {
        return std::ranges::find(settings->columns, Column::MissesAndBadCuts) != settings->columns.end();
    };
    summary.add("Combine Misses + Bad Cuts", [combined] { return combined() ? "On" : "Off"; },
        [settings, combined] {
            const bool enabled = combined();
            const auto from = enabled ? Column::MissesAndBadCuts : Column::Misses;
            const auto to = enabled ? Column::Misses : Column::MissesAndBadCuts;
            auto& columns = settings->columns;
            if (std::ranges::find(columns, to) != columns.end()) {
                std::erase(columns, from);
            } else if (const auto position = std::ranges::find(columns, from); position != columns.end()) {
                *position = to;
            } else {
                columns.push_back(to);
            }
            saveSettings(*settings);
        });

    SettingsRows left(panes[2], -17.5f, 33);
    SettingsRows right(panes[2], 17.5f, 33);
    constexpr auto regularColumns = static_cast<std::size_t>(Column::MissesAndBadCuts);
    for (std::size_t i = 0; i < regularColumns; ++i) {
        const auto column = static_cast<Column>(i);
        auto enabled = [settings, column] {
            return std::ranges::find(settings->columns, column) != settings->columns.end();
        };
        (i < regularColumns / 2 ? left : right).add(std::string(columnHeaders[i]),
            [enabled] { return enabled() ? "On" : "Off"; }, [settings, column, enabled] {
                if (enabled()) std::erase(settings->columns, column);
                else settings->columns.push_back(column);
                saveSettings(*settings);
            });
    }

    SettingsRows progress(panes[4]);
    progress.toggle("Show Progress Graph", settings, &Settings::graphEnabled);
    progress.toggle("Show Personal Best Line", settings, &Settings::showPersonalBest);
    progress.choices("Graph Metric", settings, &Settings::graphMetric, metrics);
    progress.choices("Graph Range", settings, &Settings::range, ranges);
    progress.add("Best Sort Metric", [settings] {
        const auto found = std::ranges::find(sortedColumnChoices, settings->sortColumn);
        return std::string(found == sortedColumnChoices.end() ? sortedColumnNames.front()
            : sortedColumnNames[found - sortedColumnChoices.begin()]);
    }, [settings] {
        const auto found = std::ranges::find(sortedColumnChoices, settings->sortColumn);
        const auto index = found == sortedColumnChoices.end() ? 0u
            : (static_cast<std::size_t>(found - sortedColumnChoices.begin()) + 1) % sortedColumnChoices.size();
        settings->sortColumn = sortedColumnChoices[index];
        saveSettings(*settings);
    });
    button(root, "Restore defaults", {0, -26}, {30, 5.5f}, [root, owner] {
        if (!journal->saveSettings(Settings{})) {
            logger.error("Could not restore Beat Journal defaults");
            return;
        }
        root->get_gameObject()->SetActive(false);
        Object::Destroy(root->get_gameObject());
        buildSettingsContent(owner);
    });
}

void buildSettings(HMUI::ViewController* controller) {
    controller->get_gameObject()->AddComponent<HMUI::Touchable*>();
    buildSettingsContent(controller->get_rectTransform().ptr());
}

} // namespace

void installHistoryUI(Store& store) {
    journal = &store;
    BSML::Register::RegisterSettingsMenu<BeatJournal::JournalSettingsViewController*>("Beat Journal");
    INSTALL_HOOK(logger, BJ_LeaderboardActivated);
    INSTALL_HOOK(logger, BJ_LeaderboardDestroyed);
    INSTALL_HOOK(logger, BJ_SoloActivated);
    INSTALL_HOOK(logger, BJ_SoloDeactivated);
    INSTALL_HOOK(logger, BJ_SelectionChanged);
    INSTALL_HOOK(logger, BJ_ResultsActivated);
    INSTALL_HOOK(logger, BJ_ResultsDeactivated);
}

} // namespace beat_journal

void BeatJournal::JournalSettingsViewController::DidActivate(bool firstActivation, bool, bool) {
    if (firstActivation)
        beat_journal::buildSettings(this);
}
