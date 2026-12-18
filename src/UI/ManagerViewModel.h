#pragma once

#include "Config/IdentityCatalog.h"
#include "Config/ManagerConfig.h"
#include "Runtime/OverlayPlan.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace UI
{
    enum class ManagerTab : std::uint8_t
    {
        kPeople = 0,
        kPacks = 1
    };

    enum class ViewMode : std::uint8_t
    {
        kList = 0,
        kDetail = 1
    };

    enum class StatusKind : std::uint8_t
    {
        kNeutral = 0,
        kActive = 1,
        kWarning = 2,
        kError = 3,
        kMuted = 4,
        kInfo = 5
    };

    struct SidebarRow
    {
        bool isHeader{ false };
        std::size_t flatIndex{ 0 };
        std::size_t itemIndex{ 0 }; // index into selectable items when !isHeader
        std::string title;
        std::string subtitle;
        std::string rightTag;
        StatusKind subtitleKind{ StatusKind::kMuted };
        StatusKind rightTagKind{ StatusKind::kInfo };
        bool selected{ false };
        bool active{ false };
        bool needsAttention{ false };
    };

    struct DetailChoiceRow
    {
        std::size_t index{ 0 };
        std::string label;
        std::string sublabel;
        std::string rightTag;
        StatusKind kind{ StatusKind::kNeutral };
        bool active{ false };
        bool enabled{ true };
        bool selected{ false };
        bool isTechnical{ false };
    };

    struct TechDetailRow
    {
        std::string label;
        std::string value;
    };

    struct ManagerViewSnapshot
    {
        ManagerTab tab{ ManagerTab::kPeople };
        ViewMode mode{ ViewMode::kList };
        std::string packFilter;
        std::string packFilterFriendly;
        std::size_t pendingLiveChanges{ 0 };
        bool runtimeOperational{ true };

        std::size_t peopleCount{ 0 };
        std::size_t packCount{ 0 };
        std::size_t attentionCount{ 0 };
        std::size_t nearbyCount{ 0 };

        // List view window (used when mode == kList)
        std::size_t flatTotal{ 0 };
        std::size_t flatOffset{ 0 };
        std::size_t selectableCount{ 0 };
        std::size_t selectedItem{ 0 };
        std::vector<SidebarRow> rows;
        std::string emptyTitle;
        std::string emptySubtitle;

        // Detail drawer (used when mode == kDetail)
        std::string backLabel;
        std::string detailTitle;
        std::string detailSubtitle;
        StatusKind detailSubtitleKind{ StatusKind::kMuted };
        std::string attentionBanner; // Why the selected or open entry can't load, in plain English
        std::string feedbackBanner;  // Why the last action failed, or a startup problem
        bool feedbackIsError{ false };
        std::string choicesHeading;
        std::size_t choiceTotal{ 0 };
        std::size_t choiceOffset{ 0 };
        std::vector<DetailChoiceRow> choices;

        // Collapsible technical details (collapsed by default!)
        bool showTechnical{ false };
        bool hasTechnical{ false };
        std::vector<TechDetailRow> technicalRows;

        // Live 3D NPC puppet target
        std::uint32_t previewNpcFormID{ 0 };
        std::string previewNpcName;
        std::string previewLookName;
        bool previewHasAvmPending{ false };
    };

    struct ManagerDataSource
    {
        Config::IdentityCatalog catalog;
        Config::ManagerConfig config;
        std::unordered_map<std::uint32_t, Runtime::OverlayPlan::Stage> runtimeStages;
        std::unordered_map<std::uint32_t, Runtime::AppearanceError> failures;
        std::unordered_set<std::uint32_t> nearbyBases;
        std::unordered_set<std::uint32_t> pendingReconcileBases;
        std::size_t pendingLiveChanges{ 0 };
        bool runtimeOperational{ true };
        std::string statusBanner;
    };

    struct ManagerCallbacks
    {
        std::function<bool(std::string_view packID)> togglePack;
        std::function<bool(std::string_view packID, int delta)> movePack;
        std::function<bool()> resetPackOrder;
        std::function<bool(std::string_view canonicalKey, const Config::NpcOverride& override)> setNpcOverride;
        std::function<ManagerDataSource()> refreshData;
    };

    class ManagerViewModel
    {
    public:
        static constexpr std::size_t kVisibleListRows = 17;
        static constexpr std::size_t kVisibleDetailChoices = 9;
        static constexpr std::size_t kVisibleDetailChoicesExpanded = 5;

        explicit ManagerViewModel(ManagerCallbacks callbacks = {});

        void SetData(ManagerDataSource data);
        void Refresh();
        [[nodiscard]] std::size_t DataRevision() const noexcept { return m_dataRevision; }
        void PreviewFailed(std::uint32_t id, Runtime::AppearanceError error);

        bool HandleCommand(std::string_view command, std::string_view arg = {});
        [[nodiscard]] bool ConsumeChanged() noexcept;
        [[nodiscard]] std::uint32_t PreviewNpcFormID() const;
        [[nodiscard]] ManagerViewSnapshot BuildSnapshot() const;

    private:
        struct ListItem
        {
            std::size_t dataIndex;
            std::size_t flatIndex;  // Includes headers, unlike the selectable index used by the movie.
            std::string_view header;  // Group title immediately above this item, if any.
            bool needsAttention{};
        };

        enum class Action
        {
            kPin, kOriginal, kAutomatic, kTogglePack, kMoveUp, kMoveDown, kShowPeople, kResetOrder, kTechnical
        };

        struct Choice
        {
            Action action;
            DetailChoiceRow row;
            std::string packID;
        };

        [[nodiscard]] std::size_t VisibleDetailChoiceLimit() const noexcept
        {
            return m_showTechnical ? kVisibleDetailChoicesExpanded : kVisibleDetailChoices;
        }
        [[nodiscard]] const std::string& ItemKey(const ListItem& item) const;
        [[nodiscard]] const Config::CatalogNpc* PreviewNpc() const;
        [[nodiscard]] std::size_t FlatTotal() const noexcept;
        void RebuildList();
        void ShowList(ManagerTab tab, std::string filter = {});
        void RebuildChoices();

        void ClampListWindow();
        void ClampChoiceWindow();
        void RejectChoice(const DetailChoiceRow* row);
        bool OpenDetail();
        bool ToggleTechnical();
        bool ExecuteChoice();

        ManagerCallbacks m_callbacks;
        ManagerDataSource m_data;
        std::size_t m_dataRevision{};
        ManagerTab m_tab{ ManagerTab::kPeople };
        ViewMode m_mode{ ViewMode::kList };
        std::string m_packFilter;

        std::vector<ListItem> m_items;
        std::size_t m_attentionCount{};
        std::size_t m_nearbyCount{};
        std::size_t m_selectedItem{ 0 };
        std::size_t m_flatOffset{ 0 };

        std::vector<Choice> m_choices;
        std::size_t m_choiceSelected{ 0 };
        std::size_t m_choiceOffset{ 0 };
        bool m_showTechnical{ false };

        std::string m_feedback;
        bool m_changed{ true };
    };

    // Humanizes pack folder names (e.g. "01_Frontier_Sarah" -> "Frontier Sarah").
    [[nodiscard]] std::string FriendlyDisplayName(std::string_view raw);
    [[nodiscard]] std::string PlainIssueSummary(const Config::CatalogIssue& issue);
    [[nodiscard]] const char* RuntimeStageLabel(Runtime::OverlayPlan::Stage stage) noexcept;
}
