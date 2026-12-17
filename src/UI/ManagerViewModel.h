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

    enum class AvatarStyle : std::uint8_t
    {
        kNone = 0,
        kFemale = 1,
        kMale = 2,
        kAttention = 3,
        kPack = 4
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
        AvatarStyle avatar{ AvatarStyle::kNone };
        std::uint8_t avatarHue{ 0 };
        bool selected{ false };
        bool active{ false };
    };

    struct DetailChoiceRow
    {
        std::size_t index{ 0 };
        std::string command;
        std::string arg;
        std::string label;
        std::string sublabel;
        std::string rightTag;
        StatusKind kind{ StatusKind::kNeutral };
        bool active{ false };
        bool enabled{ true };
        bool selected{ false };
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
        std::string searchQuery;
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
        std::string attentionBanner; // Plain-English explanation if something can't load
        std::string feedbackBanner;  // Short calm confirmation or error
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
        std::unordered_set<std::uint32_t> nearbyBases;
        std::size_t pendingLiveChanges{ 0 };
        bool runtimeOperational{ true };
        std::string statusBanner;
    };

    struct ManagerCallbacks
    {
        std::function<bool(std::string_view packID, std::string& feedback)> togglePack;
        std::function<bool(std::string_view packID, int delta, std::string& feedback)> movePack;
        std::function<bool(std::string& feedback)> resetPackOrder;
        std::function<bool(std::string& feedback)> resetAllOverrides;
        std::function<bool(std::string_view canonicalKey, const Config::NpcOverride& override, std::string& feedback)> setNpcOverride;
        std::function<void(std::uint32_t baseFormID)> onPreviewAppearanceChanged;
        std::function<ManagerDataSource()> refreshData;
    };

    class ManagerViewModel
    {
    public:
        static constexpr std::size_t kVisibleListRows = 12;
        static constexpr std::size_t kVisibleDetailChoices = 6;

        explicit ManagerViewModel(ManagerCallbacks a_callbacks = {});

        void SetData(ManagerDataSource a_data);
        void Refresh();

        bool HandleCommand(std::string_view a_command, std::string_view a_arg = {});
        [[nodiscard]] bool ConsumeChanged() noexcept;
        [[nodiscard]] bool IsChanged() const noexcept { return m_changed; }
        [[nodiscard]] ManagerViewSnapshot BuildSnapshot() const;

    private:
        struct FlatEntry
        {
            bool isHeader{ false };
            std::string headerTitle;
            std::size_t dataIndex{ 0 };
            std::uint8_t groupKind{ 0 }; // 0=attention, 1=nearby, 2=elsewhere
        };

        [[nodiscard]] std::vector<FlatEntry> BuildPeopleFlatList() const;
        [[nodiscard]] std::vector<std::size_t> FilteredPackIndices() const;
        [[nodiscard]] std::size_t SelectableListCount() const;
        [[nodiscard]] std::size_t SelectableIndexToFlat(const std::vector<FlatEntry>& a_flat, std::size_t a_sel) const;

        void ClampListWindow();
        void ClampChoiceWindow();
        void SetFeedback(std::string a_message, bool a_isError);
        bool ExecuteChoice(std::size_t a_choiceIndex);

        ManagerCallbacks m_callbacks;
        ManagerDataSource m_data;
        ManagerTab m_tab{ ManagerTab::kPeople };
        ViewMode m_mode{ ViewMode::kList };
        std::string m_packFilter;
        std::string m_searchQuery;

        std::size_t m_selectedItem{ 0 };
        std::size_t m_flatOffset{ 0 };

        // Selected entity identity while in kDetail mode
        std::string m_detailNpcKey;
        std::string m_detailPackID;
        std::size_t m_choiceSelected{ 0 };
        std::size_t m_choiceOffset{ 0 };
        bool m_showTechnical{ false };

        std::string m_feedback;
        bool m_feedbackIsError{ false };
        bool m_changed{ true };
    };

    // Humanizes pack folder names (e.g. "01_Frontier_Sarah" -> "Frontier Sarah").
    [[nodiscard]] std::string FriendlyDisplayName(std::string_view a_raw);
    [[nodiscard]] std::string PlainIssueSummary(const Config::CatalogIssue& a_issue);
    [[nodiscard]] const char* RuntimeStageLabel(Runtime::OverlayPlan::Stage a_stage) noexcept;
}
