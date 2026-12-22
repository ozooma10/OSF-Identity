#include "ManagerViewModel.h"

#include "Util/String.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <utility>

namespace UI
{
    namespace
    {
        bool ParseInt(const std::string_view text, int& out) noexcept
        {
            if (text.empty()) return false;
            const auto* first = text.data();
            const auto* last = first + text.size();
            const auto [ptr, ec] = std::from_chars(first, last, out);
            return ec == std::errc{} && ptr == last;
        }

        const Config::CatalogIssue* PrimaryIssue(const Config::CatalogCandidate& candidate)
        {
            const auto& issues = candidate.issues;
            if (issues.empty()) return nullptr;
            const auto error = std::ranges::find(issues, Config::IssueSeverity::kError, &Config::CatalogIssue::severity);
            return error == issues.end() ? &issues.front() : &*error;
        }

        struct NpcProblem
        {
            const Config::CatalogCandidate* failed{};
            std::string_view reason;

            [[nodiscard]] bool NeedsAttention() const noexcept { return failed || !reason.empty(); }

            [[nodiscard]] std::string Description() const
            {
                if (!failed) return std::string(reason);
                const auto* issue = PrimaryIssue(*failed);
                return issue ? PlainIssueSummary(*issue) : "This preset couldn't load.";
            }
        };

        NpcProblem ProblemFor(const Config::CatalogNpc& npc, const Runtime::ServiceSnapshot& data)
        {
            if (!npc.targetResolved) return { .reason = "This character's mod isn't loaded." };
            const auto stage = data.runtimeStages.find(npc.runtimeFormID);
            if (stage != data.runtimeStages.end() && stage->second == Runtime::OverlayPlan::Stage::Disabled) {
                return { .reason = "Face textures couldn't load." };
            }
            return { .failed = npc.FailedCandidate(data.config) };
        }

        std::string PackProblem(const Config::CatalogPack& pack)
        {
            if (pack.failedCount == 0) return pack.issueCount ? "Check pack files." : "";
            return std::format("{} {} can't load.", pack.failedCount, pack.failedCount == 1 ? "look" : "looks");
        }

        std::string SummarizeIssueValues(const Config::CatalogCandidate& candidate, const Config::CatalogIssue& error)
        {
            std::vector<std::string_view> unique;
            for (const auto& issue : candidate.issues) {
                if (issue.code == error.code && issue.severity == error.severity && !issue.value.empty() &&
                    std::ranges::find(unique, issue.value) == unique.end()) {
                    unique.push_back(issue.value);
                }
            }
            if (unique.empty()) {
                return {};
            }
            constexpr std::size_t kMaxShown = 6;
            std::string out;
            const std::size_t count = std::min(unique.size(), kMaxShown);
            for (std::size_t i = 0; i < count; ++i) {
                if (i > 0) out += ", ";
                out += unique[i];
            }
            if (unique.size() > kMaxShown) {
                out += std::format(" (+{} more)", unique.size() - kMaxShown);
            }
            return out;
        }

        std::string FriendlyPresetSublabel(const Config::CatalogCandidate& cand)
        {
            if (!cand.referencedPreset.empty()) {
                std::string stem = cand.referencedPreset;
                if (const auto slash = stem.find_last_of("/\\"); slash != std::string::npos) {
                    stem = stem.substr(slash + 1);
                }
                if (const auto dot = stem.rfind('.'); dot != std::string::npos && dot > 0) {
                    stem.resize(dot);
                }
                return "Preset: " + FriendlyDisplayName(stem);
            }
            return {};
        }

        std::string TechPresetPath(const Config::CatalogCandidate& cand)
        {
            if (!cand.referencedPreset.empty()) {
                return std::format("{} -> {}", cand.fileName, cand.referencedPreset);
            }
            return cand.relativeLabel.empty() ? cand.fileName : cand.relativeLabel;
        }

        const Config::CatalogNpc* FeaturedNpcForPack(const Config::IdentityCatalog& catalog, const std::string_view packID)
        {
            const Config::CatalogNpc* fallback = nullptr;
            for (const auto& npc : catalog.npcs) {
                if (!npc.targetResolved || npc.runtimeFormID == 0) continue;
                for (std::size_t c = 0; c < npc.candidates.size(); ++c) {
                    if (Util::EqualsASCIIFolded(npc.candidates[c].packID, packID)) {
                        if (npc.activeCandidateIndex.has_value() && *npc.activeCandidateIndex == c) {
                            return &npc;
                        }
                        if (!fallback) {
                            fallback = &npc;
                        }
                        break;
                    }
                }
            }
            return fallback;
        }
    }

    std::string FriendlyDisplayName(const std::string_view raw)
    {
        if (raw.empty()) {
            return {};
        }
        std::string_view view = raw;
        // Strip leading numeric priority prefix like "00_", "01-", "02 ".
        std::size_t i = 0;
        while (i < view.size() && std::isdigit(static_cast<unsigned char>(view[i]))) {
            ++i;
        }
        if (i > 0 && i < view.size() && (view[i] == '_' || view[i] == '-' || view[i] == ' ')) {
            std::size_t rest = i + 1;
            while (rest < view.size() && (view[rest] == '_' || view[rest] == '-' || view[rest] == ' ')) {
                ++rest;
            }
            if (rest < view.size()) {
                view = view.substr(rest);
            }
        }

        std::string out;
        out.reserve(view.size());
        bool prevSpace = false;
        for (const char ch : view) {
            if (ch == '_' || ch == '-') {
                if (!out.empty() && !prevSpace) {
                    out.push_back(' ');
                    prevSpace = true;
                }
            } else if (ch == ' ') {
                if (!out.empty() && !prevSpace) {
                    out.push_back(' ');
                    prevSpace = true;
                }
            } else {
                out.push_back(ch);
                prevSpace = false;
            }
        }
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
        return out.empty() ? std::string(raw) : out;
    }

    std::string PlainIssueSummary(const Config::CatalogIssue& issue)
    {
        if (issue.code == "plugin_not_loaded" || issue.code == "target_plugin_not_loaded") {
            return issue.value.empty()
                ? "Requires a mod that isn't enabled."
                : std::format("Requires {}, which isn't enabled.", issue.value);
        }
        if (issue.code == "bone_slider_not_found") {
            return "Needs a face slider mod that isn't installed.";
        }
        if (issue.code == "texture_not_found") {
            return "Needs a makeup or skin texture mod that isn't installed.";
        }
        if (issue.code == "headpart_not_found" || issue.code == "headpart_not_valid_for_race") {
            return "Needs a hair, eye, or headpart mod that isn't installed.";
        }
        if (issue.code == "referenced_preset_missing") {
            return "The CharGen preset this pack points to isn't installed.";
        }
        if (issue.code == "target_sex_mismatch" || issue.code == "target_race_mismatch") {
            return "This preset doesn't match this character's body type or race.";
        }
        if (issue.code == "color_catalog_atom_not_found") {
            return "Uses a custom hair, eye, or skin color that isn't available.";
        }
        if (issue.code == "unsupported_version") {
            return "Saved in an unsupported CharGenMenu format.";
        }
        if (issue.code == "missing_dependency") {
            return "Preset file is missing a required mod entry.";
        }
        return "This preset couldn't load. See Technical details.";
    }

    const char* RuntimeStageLabel(const Runtime::OverlayPlan::Stage stage) noexcept
    {
        switch (stage) {
        case Runtime::OverlayPlan::Stage::Dormant: return "Waiting for the NPC to load";
        case Runtime::OverlayPlan::Stage::Submit: return "Preparing face textures";
        case Runtime::OverlayPlan::Stage::Compose: return "Compositing face textures";
        case Runtime::OverlayPlan::Stage::Publish: return "Publishing face textures";
        case Runtime::OverlayPlan::Stage::Rebind: return "Restoring after load";
        case Runtime::OverlayPlan::Stage::Ready: return "Ready";
        case Runtime::OverlayPlan::Stage::Disabled: return "Disabled";
        default: return "Unknown";
        }
    }

    ManagerViewModel::ManagerViewModel(ManagerCallbacks callbacks)
        : m_callbacks(std::move(callbacks))
    {}

    void ManagerViewModel::SetData(Runtime::ServiceSnapshot data)
    {
        // A priority change can reorder packs or move a person into another group.
        const auto key = m_items.empty() ? std::string{} : ItemKey(m_items[m_selectedItem]);
        ++m_dataRevision;
        m_data = std::move(data);
        RebuildList();
        if (!key.empty() || m_mode == ViewMode::kDetail) {
            const auto selected = std::ranges::find_if(m_items, [&](const ListItem& item) {
                return Util::EqualsASCIIFolded(ItemKey(item), key);
            });
            if (selected != m_items.end()) {
                m_selectedItem = selected - m_items.begin();
            } else {
                m_mode = ViewMode::kList;
                m_showTechnical = false;
                m_feedback.clear();
            }
        }
        ClampListWindow();
        RebuildChoices();
        ClampChoiceWindow();
        m_changed = true;
    }

    void ManagerViewModel::Refresh()
    {
        if (m_callbacks.refreshData) {
            SetData(m_callbacks.refreshData());
        }
    }

    void ManagerViewModel::PreviewFailed(std::uint32_t id, Runtime::AppearanceError error)
    {
        m_data.failures.insert_or_assign(id, error);
        m_changed = true;
    }

    bool ManagerViewModel::ConsumeChanged() noexcept
    {
        // A background save may finish after the last command refreshed the catalog.
        const auto configRevision = m_data.configWriter ? m_data.configWriter->ErrorRevision() : 0;
        const auto studioRevision = m_data.studioWriter ? m_data.studioWriter->ErrorRevision() : 0;
        const bool configChanged = std::exchange(m_saveErrorRevision, configRevision) != configRevision;
        const bool studioChanged = std::exchange(m_studioErrorRevision, studioRevision) != studioRevision;
        return std::exchange(m_changed, false) || configChanged || studioChanged;
    }

    void ManagerViewModel::RejectChoice(const DetailChoiceRow* row)
    {
        m_feedback = row && !row->enabled && !row->sublabel.empty() ? row->sublabel : "That didn't work. See OSF Identity.log.";
        m_changed = true;
    }

    const std::string& ManagerViewModel::ItemKey(const ListItem& item) const
    {
        return m_tab == ManagerTab::kPeople ? m_data.catalog.npcs[item.dataIndex].canonicalKey :
                                             m_data.catalog.packs[item.dataIndex].id;
    }

    void ManagerViewModel::RebuildList()
    {
        m_items.clear();
        m_attentionCount = 0;
        std::vector<std::size_t> attention;
        std::vector<std::size_t> nearby;
        std::vector<std::size_t> elsewhere;
        for (std::size_t i = 0; i < m_data.catalog.npcs.size(); ++i) {
            const auto& npc = m_data.catalog.npcs[i];
            const bool problem = ProblemFor(npc, m_data).NeedsAttention();
            if (problem) ++m_attentionCount;
            if (m_tab != ManagerTab::kPeople) continue;
            if (!m_packFilter.empty()) {
                const auto inPack = [&](const auto& candidate) { return Util::EqualsASCIIFolded(candidate.packID, m_packFilter); };
                if (std::ranges::none_of(npc.candidates, inPack)) continue;
            }

            if (problem) attention.push_back(i);
            else if (npc.targetResolved && m_data.nearbyBases.contains(npc.runtimeFormID)) nearby.push_back(i);
            else elsewhere.push_back(i);
        }

        if (m_tab == ManagerTab::kPacks) {
            for (std::size_t i = 0; i < m_data.catalog.packs.size(); ++i) {
                m_items.push_back({ i, i, {} });
            }
            return;
        }

        std::size_t flat = 0;
        const auto append = [&](std::string_view header, const auto& group, bool problem = false) {
            if (group.empty()) return;
            ++flat;
            for (const auto index : group) {
                m_items.push_back({ index, flat++, header, problem });
                header = {};
            }
        };
        append("Needs attention", attention, true);
        append("Nearby", nearby);
        append("Elsewhere", elsewhere);
    }

    void ManagerViewModel::ShowList(const ManagerTab tab, std::string filter)
    {
        m_tab = tab;
        m_mode = ViewMode::kList;
        m_packFilter = std::move(filter);
        m_choices.clear();
        m_selectedItem = 0;
        m_flatOffset = 0;
        m_showTechnical = false;
        m_feedback.clear();
        RebuildList();
        m_changed = true;
    }

    std::size_t ManagerViewModel::FlatTotal() const noexcept
    {
        return m_items.empty() ? 0 : m_items.back().flatIndex + 1;
    }

    void ManagerViewModel::ClampListWindow()
    {
        if (m_items.empty()) {
            m_selectedItem = m_flatOffset = 0;
            return;
        }
        m_selectedItem = std::min(m_selectedItem, m_items.size() - 1);
        const auto& item = m_items[m_selectedItem];
        const auto top = item.header.empty() ? item.flatIndex : item.flatIndex - 1;
        if (top < m_flatOffset) {
            m_flatOffset = top;
        } else if (item.flatIndex >= m_flatOffset + kVisibleListRows) {
            m_flatOffset = item.flatIndex - kVisibleListRows + 1;
        }
        const auto total = FlatTotal();
        m_flatOffset = std::min(m_flatOffset, total > kVisibleListRows ? total - kVisibleListRows : 0);
    }

    const Config::CatalogNpc* ManagerViewModel::PreviewNpc() const
    {
        if (m_items.empty()) return nullptr;
        const auto& item = m_items[m_selectedItem];
        if (m_tab == ManagerTab::kPeople) return &m_data.catalog.npcs[item.dataIndex];
        return FeaturedNpcForPack(m_data.catalog, ItemKey(item));
    }

    std::uint32_t ManagerViewModel::PreviewNpcFormID() const
    {
        const auto* npc = PreviewNpc();
        return npc && npc->targetResolved ? npc->runtimeFormID : 0;
    }

    void ManagerViewModel::ClampChoiceWindow()
    {
        const auto total = m_choices.size();
        if (total == 0) {
            m_choiceSelected = 0;
            m_choiceOffset = 0;
            return;
        }
        const auto visible = VisibleDetailChoiceLimit();
        if (m_choiceSelected >= total) {
            m_choiceSelected = total - 1;
        }
        if (m_choiceSelected < m_choiceOffset) {
            m_choiceOffset = m_choiceSelected;
        } else if (m_choiceSelected >= m_choiceOffset + visible) {
            m_choiceOffset = m_choiceSelected - visible + 1;
        }
        const auto maxOff = total > visible ? (total - visible) : 0;
        if (m_choiceOffset > maxOff) {
            m_choiceOffset = maxOff;
        }
    }

    void ManagerViewModel::RebuildChoices()
    {
        using enum Action;
        m_choices.clear();
        if (m_mode != ViewMode::kDetail) return;

        if (m_tab == ManagerTab::kPeople) {
            const auto& npc = m_data.catalog.npcs[m_items[m_selectedItem].dataIndex];
            if (npc.targetResolved) {
                for (std::size_t index = 0; index < npc.candidates.size(); ++index) {
                    const auto& candidate = npc.candidates[index];
                    const bool active = npc.activeCandidateIndex == index;
                    const bool disabled = m_data.config.IsPackDisabled(candidate.packID);
                    const bool failed = candidate.IsFailed();
                    std::string reason;
                    if (disabled) {
                        reason = "Turn this pack on in Packs first.";
                    } else if (failed) {
                        reason = NpcProblem{ .failed = &candidate }.Description();
                    } else {
                        reason = FriendlyPresetSublabel(candidate);
                    }
                    m_choices.push_back({ kPin, {
                        .label = FriendlyDisplayName(candidate.packID),
                        .sublabel = std::move(reason),
                        .rightTag = active ? "" : (disabled ? "Pack off" : (failed ? "Can't load" : "")),
                        .kind = active ? StatusKind::kActive : (failed && !disabled ? StatusKind::kWarning : StatusKind::kMuted),
                        .active = active,
                        .enabled = !disabled && !failed
                    }, candidate.packID });
                }
                const bool original = npc.effectiveOverride.mode == Config::NpcOverrideMode::kVanilla;
                m_choices.push_back({ kOriginal, {
                    .label = "Original look",
                    .kind = original ? StatusKind::kActive : StatusKind::kMuted,
                    .active = original
                } });
                if (npc.effectiveOverride.mode != Config::NpcOverrideMode::kAuto) {
                    m_choices.push_back({ kAutomatic, { .label = "Automatic", .sublabel = "Uses your pack order." } });
                }
            }
        } else {
            const auto& pack = m_data.catalog.packs[m_selectedItem];
            const bool canMoveUp = pack.priorityIndex > 0;
            const bool canMoveDown = pack.priorityIndex + 1 < m_data.catalog.packs.size();
            m_choices.push_back({ kTogglePack, {
                .label = "Use this pack",
                .rightTag = pack.enabled ? "On" : "Off",
                .kind = pack.enabled ? StatusKind::kActive : StatusKind::kMuted,
                .active = pack.enabled
            } });
            m_choices.push_back({ kMoveUp, {
                .label = "Move up",
                .sublabel = canMoveUp ? "Higher packs win conflicts." : "Already at the top.",
                .enabled = canMoveUp
            } });
            m_choices.push_back({ kMoveDown, {
                .label = "Move down",
                .sublabel = canMoveDown ? "Higher packs win conflicts." : "Already at the bottom.",
                .enabled = canMoveDown
            } });
            m_choices.push_back({ kShowPeople, {
                .label = "Show people",
                .sublabel = pack.totalEntries ? "" : "No people in this pack.",
                .rightTag = std::to_string(pack.totalEntries),
                .kind = StatusKind::kInfo,
                .enabled = pack.totalEntries > 0
            } });
            if (!m_data.config.packOrder.empty()) {
                m_choices.push_back({ kResetOrder, { .label = "Reset pack order", .sublabel = "Sorts packs by name." } });
            }
        }
        m_choices.push_back({ kTechnical, { .label = "Technical details", .kind = StatusKind::kInfo, .isTechnical = true } });
    }

    bool ManagerViewModel::OpenDetail()
    {
        if (m_items.empty()) return false;
        m_mode = ViewMode::kDetail;
        m_choiceSelected = 0;
        m_choiceOffset = 0;
        m_showTechnical = false;
        m_feedback.clear();
        RebuildChoices();
        m_changed = true;
        return true;
    }

    bool ManagerViewModel::ToggleTechnical()
    {
        if (m_mode != ViewMode::kDetail) return false;
        m_showTechnical = !m_showTechnical;
        m_feedback.clear();
        ClampChoiceWindow();
        m_changed = true;
        return true;
    }

    bool ManagerViewModel::ExecuteChoice()
    {
        using enum Action;
        const auto& choice = m_choices[m_choiceSelected];
        if (!choice.row.enabled) {
            RejectChoice(&choice.row);
            return false;
        }

        const auto& key = ItemKey(m_items[m_selectedItem]);
        const auto action = choice.action;
        m_feedback.clear();
        m_changed = true;
        bool ok = false;
        switch (action) {
        case kTechnical:
            return ToggleTechnical();
        case kShowPeople:
            ShowList(ManagerTab::kPeople, key);
            return true;
        case kPin:
        case kOriginal:
        case kAutomatic:
            if (m_callbacks.setNpcOverride) {
                using enum Config::NpcOverrideMode;
                const auto mode = action == kPin ? kPack : (action == kOriginal ? kVanilla : kAuto);
                ok = m_callbacks.setNpcOverride(key, { mode, choice.packID });
            }
            break;
        case kTogglePack:
            ok = m_callbacks.togglePack && m_callbacks.togglePack(key);
            break;
        case kMoveUp:
        case kMoveDown:
            ok = m_callbacks.movePack && m_callbacks.movePack(key, action == kMoveUp ? -1 : 1);
            break;
        case kResetOrder:
            ok = m_callbacks.resetPackOrder && m_callbacks.resetPackOrder();
            break;
        }
        if (ok) {
            Refresh();
            return true;
        }

        // Preparing a preset on first use can change its availability and reason.
        const auto packID = choice.packID;
        Refresh();
        const auto failed = std::ranges::find_if(m_choices, [&](const Choice& current) {
            return current.action == action && Util::EqualsASCIIFolded(current.packID, packID);
        });
        RejectChoice(failed == m_choices.end() ? nullptr : &failed->row);
        return false;
    }

    bool ManagerViewModel::HandleCommand(const std::string_view command, const std::string_view arg)
    {
        if (command == "tab" || command == "toggleTab") {
            auto next = m_tab == ManagerTab::kPeople ? ManagerTab::kPacks : ManagerTab::kPeople;
            if (command == "tab") {
                int index;
                if (!ParseInt(arg, index) || (index != 0 && index != 1)) return false;
                next = static_cast<ManagerTab>(index);
            }
            if (m_tab != next || m_mode != ViewMode::kList) ShowList(next);
            return true;
        }

        if (command == "back" && m_mode == ViewMode::kDetail) {
            m_mode = ViewMode::kList;
            m_choices.clear();
            m_showTechnical = false;
            m_feedback.clear();
            ClampListWindow();
            m_changed = true;
            return true;
        }

        if (command == "back" || command == "clearPackFilter") {
            if (m_packFilter.empty()) return command == "clearPackFilter";
            ShowList(ManagerTab::kPeople);
            return true;
        }

        if (command == "toggleTechnical") return ToggleTechnical();

        if (command == "hoverRow" || command == "openRow") {
            int index;
            if (m_mode != ViewMode::kList || !ParseInt(arg, index) || index < 0 || std::cmp_greater_equal(index, m_items.size())) {
                return false;
            }
            const auto item = static_cast<std::size_t>(index);
            if (command == "openRow") {
                m_selectedItem = item;
                ClampListWindow();
                return OpenDetail();
            }
            const auto flat = m_items[item].flatIndex;
            if (item == m_selectedItem || flat < m_flatOffset || flat >= m_flatOffset + kVisibleListRows) return false;
            m_selectedItem = item;
            m_changed = true;
            return true;
        }

        if (command == "scroll") {
            int delta = 0;
            if (!ParseInt(arg, delta) || delta == 0) return false;
            if (m_mode == ViewMode::kList) {
                const auto flatTotal = FlatTotal();
                if (flatTotal <= kVisibleListRows) return false;
                const auto maxOff = flatTotal - kVisibleListRows;
                const auto next = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(
                    static_cast<std::ptrdiff_t>(m_flatOffset) + delta,
                    0,
                    static_cast<std::ptrdiff_t>(maxOff)));
                if (next != m_flatOffset) {
                    m_flatOffset = next;
                    const auto selected = m_items[m_selectedItem].flatIndex;
                    if (selected < next) {
                        const auto first = std::ranges::lower_bound(m_items, next, {}, &ListItem::flatIndex);
                        m_selectedItem = first - m_items.begin();
                    } else if (selected >= next + kVisibleListRows) {
                        const auto end = std::ranges::lower_bound(m_items, next + kVisibleListRows, {}, &ListItem::flatIndex);
                        m_selectedItem = end - m_items.begin() - 1;
                    }
                    m_changed = true;
                    return true;
                }
            } else {
                const auto visible = VisibleDetailChoiceLimit();
                const auto total = m_choices.size();
                if (total <= visible) return false;
                const auto maxOff = total - visible;
                const auto next = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(
                    static_cast<std::ptrdiff_t>(m_choiceOffset) + delta,
                    0,
                    static_cast<std::ptrdiff_t>(maxOff)));
                if (next != m_choiceOffset) {
                    m_choiceOffset = next;
                    if (m_choiceSelected < m_choiceOffset) {
                        m_choiceSelected = m_choiceOffset;
                        m_feedback.clear();
                    } else if (m_choiceSelected >= m_choiceOffset + visible) {
                        m_choiceSelected = m_choiceOffset + visible - 1;
                        m_feedback.clear();
                    }
                    m_changed = true;
                    return true;
                }
            }
            return false;
        }

        if (command == "move") {
            int delta = 0;
            if (!ParseInt(arg, delta) || delta == 0) return false;
            if (m_mode == ViewMode::kList) {
                const auto total = m_items.size();
                if (total == 0) return false;
                const auto next = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(
                    static_cast<std::ptrdiff_t>(m_selectedItem) + delta,
                    0,
                    static_cast<std::ptrdiff_t>(total) - 1));
                if (next != m_selectedItem) {
                    m_selectedItem = next;
                    ClampListWindow();
                    m_changed = true;
                    return true;
                }
            } else {
                const auto total = m_choices.size();
                if (total == 0) return false;
                const auto next = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(
                    static_cast<std::ptrdiff_t>(m_choiceSelected) + delta,
                    0,
                    static_cast<std::ptrdiff_t>(total) - 1));
                if (next != m_choiceSelected) {
                    m_choiceSelected = next;
                    m_feedback.clear();
                    ClampChoiceWindow();
                    m_changed = true;
                    return true;
                }
            }
            return false;
        }

        if (command == "activate") {
            return m_mode == ViewMode::kDetail ? ExecuteChoice() : OpenDetail();
        }

        if (command == "hoverChoice" || command == "clickChoice") {
            int index;
            if (m_mode != ViewMode::kDetail || !ParseInt(arg, index) || index < 0 || std::cmp_greater_equal(index, m_choices.size())) {
                return false;
            }
            const auto next = static_cast<std::size_t>(index);
            if (command == "clickChoice") {
                m_choiceSelected = next;
                ClampChoiceWindow();
                return ExecuteChoice();
            }
            if (next == m_choiceSelected || next < m_choiceOffset || next >= m_choiceOffset + VisibleDetailChoiceLimit()) {
                return false;
            }
            m_choiceSelected = next;
            m_feedback.clear();
            m_changed = true;
            return true;
        }
        return false;
    }

    ManagerViewSnapshot ManagerViewModel::BuildSnapshot() const
    {
        ManagerViewSnapshot snap{};
        snap.tab = m_tab;
        snap.mode = m_mode;
        snap.packFilter = m_packFilter;
        snap.packFilterFriendly = FriendlyDisplayName(m_packFilter);
        snap.pendingLiveChanges = m_data.pendingLiveChanges;
        snap.runtimeOperational = m_data.runtimeOperational;
        snap.peopleCount = m_data.catalog.npcs.size();
        snap.packCount = m_data.catalog.packs.size();
        snap.showTechnical = m_showTechnical;

        snap.attentionCount = m_attentionCount;

        if (!m_feedback.empty()) {
            snap.feedbackBanner = m_feedback;
            snap.feedbackIsError = true;
        } else if (!m_data.failures.empty()) {
            snap.feedbackBanner = "Some looks could not be applied. See OSF Identity.log.";
            snap.feedbackIsError = true;
        } else if (!m_data.statusBanner.empty()) {
            snap.feedbackBanner = m_data.statusBanner;
            snap.feedbackIsError = !m_data.runtimeOperational;
        } else if (m_data.configWriter && m_data.configWriter->ErrorRevision()) {
            if (const auto error = m_data.configWriter->LastError(); !error.empty()) {
                snap.feedbackBanner = "Couldn't save manager.json: " + error;
                snap.feedbackIsError = true;
            }
        } else if (m_data.studioWriter && m_data.studioWriter->ErrorRevision()) {
            if (const auto error = m_data.studioWriter->LastError(); !error.empty()) {
                snap.feedbackBanner = "Couldn't save CharUI Studio edit: " + error;
                snap.feedbackIsError = true;
            }
        }

        const auto populatePreviewFromNpc = [&](const Config::CatalogNpc& npc) {
            snap.previewNpcFormID = npc.targetResolved ? npc.runtimeFormID : 0u;
            snap.previewNpcName = npc.displayName;
            const auto id = npc.runtimeFormID;
            if (const auto failure = m_data.failures.find(id); failure != m_data.failures.end()) {
                using enum Runtime::AppearanceError;
                snap.previewLookName = "Needs attention";
                if (m_feedback.empty()) {
                    snap.feedbackIsError = true;
                    if (failure->second == kIncomplete) {
                        snap.feedbackBanner = npc.displayName + ": Appearance may be incomplete. Restart Starfield.";
                    } else if (failure->second == kCloneRestore) {
                        snap.feedbackBanner = npc.displayName + ": Some copies could not be updated. Restart Starfield.";
                    } else {
                        const auto look = npc.activeCandidateIndex ?
                            FriendlyDisplayName(npc.candidates[*npc.activeCandidateIndex].packID) :
                            npc.SelectionFailed(m_data.config) ? "the selected pack" : "Original look";
                        snap.feedbackBanner = npc.displayName + ": Couldn't apply " + look + ". See OSF Identity.log.";
                    }
                }
                return;
            }
            if (const auto stage = m_data.runtimeStages.find(id);
                stage != m_data.runtimeStages.end() && stage->second == Runtime::OverlayPlan::Stage::Disabled) {
                snap.previewLookName = "Needs attention";
                if (m_feedback.empty()) {
                    snap.feedbackIsError = true;
                    snap.feedbackBanner = npc.displayName + ": Appearance update failed. See OSF Identity.log.";
                }
                return;
            }
            if (npc.activeCandidateIndex.has_value()) {
                const auto& win = npc.candidates[*npc.activeCandidateIndex];
                snap.previewLookName = FriendlyDisplayName(win.packID);
                snap.previewHasAvmPending = win.avmLayerCount > 0 &&
                    (m_data.pendingReconcileBases.contains(npc.runtimeFormID) ||
                     !m_data.runtimeStages.contains(npc.runtimeFormID) ||
                     m_data.runtimeStages.at(npc.runtimeFormID) != Runtime::OverlayPlan::Stage::Ready);
            } else if (npc.effectiveOverride.mode == Config::NpcOverrideMode::kVanilla) {
                snap.previewLookName = "Original look";
            } else if (ProblemFor(npc, m_data).NeedsAttention()) {
                snap.previewLookName = "Needs attention";
            } else {
                snap.previewLookName = "Original look";
            }
        };

        const auto* preview = PreviewNpc();
        if (preview) populatePreviewFromNpc(*preview);
        if (m_mode == ViewMode::kList) {
            snap.flatTotal = FlatTotal();
            snap.flatOffset = m_flatOffset;
            snap.selectableCount = m_items.size();
            snap.selectedItem = m_selectedItem;
            if (m_tab == ManagerTab::kPeople) {
                if (m_items.empty()) {
                    snap.emptyTitle = m_data.catalog.npcs.empty() ? "No appearance packs installed" : "No people in this pack";
                    snap.emptySubtitle = m_data.catalog.npcs.empty()
                        ? "Install one with your mod manager, then restart Starfield."
                        : "Clear the pack filter to view everyone.";
                } else if (m_items[m_selectedItem].needsAttention) {
                    snap.attentionBanner = ProblemFor(*preview, m_data).Description();
                }

                const auto first = std::ranges::lower_bound(m_items, m_flatOffset, {}, &ListItem::flatIndex);
                const auto end = m_flatOffset + kVisibleListRows;
                for (auto it = first; it != m_items.end() && it->flatIndex <= end; ++it) {
                    const auto& item = *it;
                    if (!item.header.empty() && item.flatIndex > m_flatOffset) {
                        snap.rows.push_back(SidebarRow{
                            .isHeader = true,
                            .flatIndex = item.flatIndex - 1,
                            .title = std::string(item.header)
                        });
                    }
                    if (item.flatIndex == end) break;
                    const auto& npc = m_data.catalog.npcs[item.dataIndex];
                    const bool attention = item.needsAttention;
                    SidebarRow row{};
                    row.isHeader = false;
                    row.flatIndex = item.flatIndex;
                    row.itemIndex = it - m_items.begin();
                    row.title = npc.displayName;
                    row.selected = row.itemIndex == m_selectedItem;
                    row.needsAttention = attention;

                    if (attention) {
                        const auto* failed = ProblemFor(npc, m_data).failed;
                        row.subtitle = failed ? std::format("{} can't load", FriendlyDisplayName(failed->packID)) : "Needs attention";
                        row.subtitleKind = StatusKind::kWarning;
                    } else if (npc.activeCandidateIndex.has_value()) {
                        const auto& win = npc.candidates[*npc.activeCandidateIndex];
                        row.active = true;
                        row.subtitle = FriendlyDisplayName(win.packID);
                        row.subtitleKind = StatusKind::kMuted;
                    } else if (npc.effectiveOverride.mode == Config::NpcOverrideMode::kVanilla) {
                        row.subtitle = "Original look";
                        row.subtitleKind = StatusKind::kMuted;
                    } else {
                        row.subtitle = "Original look (pack off)";
                        row.subtitleKind = StatusKind::kMuted;
                    }

                    if (!attention && npc.candidates.size() > 1) {
                        row.rightTag = std::format("{} packs", npc.candidates.size());
                        row.rightTagKind = StatusKind::kInfo;
                    }
                    snap.rows.push_back(std::move(row));
                }
            } else {
                const auto packCount = m_data.catalog.packs.size();
                if (packCount == 0) {
                    snap.emptyTitle = "No appearance packs installed";
                    snap.emptySubtitle = "Install one with your mod manager, then restart Starfield.";
                } else {
                    const auto& selectedPack = m_data.catalog.packs[snap.selectedItem];
                    if (selectedPack.enabled) {
                        snap.attentionBanner = PackProblem(selectedPack);
                    }
                }

                const auto end = std::min(packCount, snap.flatOffset + kVisibleListRows);
                for (std::size_t pos = snap.flatOffset; pos < end; ++pos) {
                    const auto& pack = m_data.catalog.packs[pos];
                    SidebarRow row{};
                    row.isHeader = false;
                    row.flatIndex = pos;
                    row.itemIndex = pos;
                    row.title = FriendlyDisplayName(pack.id);
                    row.selected = (pos == snap.selectedItem);
                    row.active = pack.enabled;
                    row.needsAttention = pack.enabled && (pack.failedCount > 0 || pack.issueCount > 0);

                    if (!pack.enabled) {
                        row.subtitle = "Turned off";
                        row.subtitleKind = StatusKind::kMuted;
                        row.rightTag = "Off";
                        row.rightTagKind = StatusKind::kMuted;
                    } else if (row.needsAttention) {
                        row.subtitle = std::format("{} active · {}", pack.activeCount, PackProblem(pack));
                        row.subtitleKind = StatusKind::kWarning;
                        row.rightTag = std::format("#{}", pack.priorityIndex + 1);
                        row.rightTagKind = StatusKind::kWarning;
                    } else {
                        row.subtitle = pack.shadowedCount > 0
                            ? std::format("{} active · {} overridden", pack.activeCount, pack.shadowedCount)
                            : std::format("{} {}", pack.activeCount, pack.activeCount == 1 ? "person" : "people");
                        row.subtitleKind = StatusKind::kMuted;
                        row.rightTag = std::format("#{}", pack.priorityIndex + 1);
                        row.rightTagKind = StatusKind::kInfo;
                    }
                    snap.rows.push_back(std::move(row));
                }
            }
            return snap;
        }

        snap.hasTechnical = true;
        snap.choiceTotal = m_choices.size();
        snap.choiceOffset = m_choiceOffset;
        const auto end = std::min(m_choices.size(), m_choiceOffset + VisibleDetailChoiceLimit());
        snap.choices.reserve(end - m_choiceOffset);
        for (auto i = m_choiceOffset; i < end; ++i) {
            auto& row = snap.choices.emplace_back(m_choices[i].row);
            row.index = i;
            row.selected = i == m_choiceSelected;
            if (row.isTechnical) {
                row.rightTag = m_showTechnical ? "Hide" : "Show";
                row.active = m_showTechnical;
            }
        }

        if (m_tab == ManagerTab::kPeople) {
            snap.backLabel = "People";
            const auto& npc = *preview;
            const auto problem = ProblemFor(npc, m_data);
            const bool nearby = npc.targetResolved && m_data.nearbyBases.contains(npc.runtimeFormID);
            snap.detailTitle = npc.displayName;
            if (problem.NeedsAttention()) {
                snap.detailSubtitle = "Needs attention";
                snap.attentionBanner = problem.Description();
            } else if (nearby) {
                snap.detailSubtitle = "Nearby";
            } else {
                snap.detailSubtitle = "Elsewhere";
            }

            snap.choicesHeading = npc.targetResolved ? "Look" : "Details";
            if (!m_showTechnical) return snap;
            if (const auto* failed = problem.failed) {
                snap.technicalRows.push_back({ "Failed pack", failed->packID });
                if (const auto* issue = PrimaryIssue(*failed)) {
                    snap.technicalRows.push_back({ "Detail", issue->message });
                    auto values = SummarizeIssueValues(*failed, *issue);
                    if (!values.empty()) {
                        snap.technicalRows.push_back({
                            issue->code == "bone_slider_not_found" ? "Missing IDs" : "Missing item", std::move(values) });
                    }
                    snap.technicalRows.push_back({ "Error code", issue->code });
                }
                snap.technicalRows.push_back({ "Failed file", TechPresetPath(*failed) });
            }
            snap.technicalRows.push_back({ "Form ID", npc.targetResolved
                ? std::format("{} (0x{:08X})", npc.canonicalKey, npc.runtimeFormID)
                : npc.canonicalKey });
            if (!npc.editorID.empty()) snap.technicalRows.push_back({ "Editor ID", npc.editorID });
            if (npc.targetResolved) {
                snap.technicalRows.push_back({ "Traits", std::format("{} / {} / {}",
                    npc.raceName.empty() ? "Unknown" : npc.raceName,
                    npc.sex.empty() ? "Unknown" : npc.sex,
                    npc.isUnique ? "Unique" : "Leveled") });
            }
            if (npc.activeCandidateIndex.has_value()) {
                const auto& win = npc.candidates[*npc.activeCandidateIndex];
                snap.technicalRows.push_back({ "Active pack", win.packID });
                snap.technicalRows.push_back({ "Preset file", TechPresetPath(win) });
                if (win.parsed) {
                    snap.technicalRows.push_back({ "Layers / Parts", std::format("{}  ·  {} AVM  ·  {} headparts",
                        win.format, win.avmLayerCount, win.headPartCount) });
                }
            }
            if (const auto stIt = m_data.runtimeStages.find(npc.runtimeFormID); stIt != m_data.runtimeStages.end()) {
                snap.technicalRows.push_back({ "Runtime state", RuntimeStageLabel(stIt->second) });
            }
        } else {
            snap.backLabel = "Packs";
            const auto& pack = m_data.catalog.packs[m_selectedItem];
            snap.detailTitle = FriendlyDisplayName(pack.id);
            snap.detailSubtitle = std::format("Priority #{} of {}  ·  {}", pack.priorityIndex + 1, m_data.catalog.packs.size(),
                pack.enabled ? std::format("{} active", pack.activeCount) : "Turned off");

            snap.attentionBanner = PackProblem(pack);

            snap.choicesHeading = "Options";
            if (!m_showTechnical) return snap;
            if (Util::EqualsASCIIFolded(pack.id, Config::kStudioPackID)) {
                snap.technicalRows.push_back({ "Storage", "SFSE/OSFIdentity/Studio" });
            } else {
                snap.technicalRows.push_back({ "Folder name", pack.id });
            }
            snap.technicalRows.push_back({ "Entries", std::format("{} total  ·  {} active  ·  {} overridden  ·  {} failed",
                pack.totalEntries, pack.activeCount, pack.shadowedCount, pack.failedCount) });
            m_data.catalog.VisitIssues([&](const Config::CatalogIssue& issue) {
                if (Util::EqualsASCIIFolded(issue.packID, pack.id)) {
                    const auto& value = issue.fileLabel.empty() ? issue.message : issue.fileLabel;
                    const bool duplicate = std::ranges::any_of(snap.technicalRows, [&](const TechDetailRow& row) {
                        return row.label == issue.code && row.value == value;
                    });
                    if (!duplicate) {
                        snap.technicalRows.push_back({ issue.code, value });
                    }
                }
                return snap.technicalRows.size() < 18;
            });
        }

        return snap;
    }
}
