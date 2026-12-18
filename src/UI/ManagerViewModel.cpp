#include "ManagerViewModel.h"

#include "Util/String.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>

namespace UI
{
    namespace
    {
        bool ParseInt(const std::string_view a_text, int& a_out) noexcept
        {
            if (a_text.empty()) return false;
            const auto* first = a_text.data();
            const auto* last = first + a_text.size();
            const auto [ptr, ec] = std::from_chars(first, last, a_out);
            return ec == std::errc{} && ptr == last;
        }

        bool NpcNeedsAttention(
            const Config::CatalogNpc& a_npc,
            const std::unordered_map<std::uint32_t, Runtime::OverlayPlan::Stage>& a_stages) noexcept
        {
            if (!a_npc.targetResolved) {
                return true;
            }
            if (const auto it = a_stages.find(a_npc.runtimeFormID);
                it != a_stages.end() && it->second == Runtime::OverlayPlan::Stage::Disabled) {
                return true;
            }
            if (!a_npc.activeCandidateIndex.has_value() &&
                a_npc.effectiveOverride.mode != Config::NpcOverrideMode::kVanilla &&
                a_npc.HasIssues()) {
                return true;
            }
            // Also surface when the user pinned a specific pack that failed validation.
            if (a_npc.effectiveOverride.mode == Config::NpcOverrideMode::kPack) {
                for (const auto& cand : a_npc.candidates) {
                    if (Util::EqualsASCIIFolded(cand.packID, a_npc.effectiveOverride.pack) && cand.IsFailed()) {
                        return true;
                    }
                }
            }
            return false;
        }

        std::string FirstFailedPackLabel(const Config::CatalogNpc& a_npc)
        {
            for (const auto& cand : a_npc.candidates) {
                if (cand.IsFailed()) {
                    return FriendlyDisplayName(cand.packID);
                }
            }
            return a_npc.candidates.empty() ? std::string{} : FriendlyDisplayName(a_npc.candidates.front().packID);
        }

        const Config::CatalogIssue* FirstNpcIssue(const Config::CatalogNpc& a_npc) noexcept
        {
            for (const auto& cand : a_npc.candidates) {
                if (!cand.issues.empty()) {
                    return &cand.issues.front();
                }
            }
            return nullptr;
        }

        std::string NpcProblem(const Config::CatalogNpc& a_npc)
        {
            if (!a_npc.targetResolved) {
                return "This character's mod isn't loaded.";
            }
            if (const auto* issue = FirstNpcIssue(a_npc)) {
                return PlainIssueSummary(*issue);
            }
            return "Face textures couldn't load.";
        }

        std::string PackProblem(const Config::CatalogPack& a_pack)
        {
            const auto count = std::max(a_pack.failedCount, a_pack.issueCount);
            return count == 0 ? std::string{}
                : std::format("{} {} can't load.", count, count == 1 ? "look" : "looks");
        }

        std::string SummarizeIssueValues(const Config::CatalogNpc& a_npc, const std::string_view a_code)
        {
            std::vector<std::string> unique;
            for (const auto& cand : a_npc.candidates) {
                for (const auto& issue : cand.issues) {
                    if (issue.code == a_code && !issue.value.empty()) {
                        if (std::ranges::find(unique, issue.value) == unique.end()) {
                            unique.push_back(issue.value);
                        }
                    }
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

        std::string FriendlyPresetSublabel(const Config::CatalogCandidate& a_cand)
        {
            if (!a_cand.referencedPreset.empty()) {
                std::string stem = a_cand.referencedPreset;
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

        std::string TechPresetPath(const Config::CatalogCandidate& a_cand)
        {
            if (!a_cand.referencedPreset.empty()) {
                return std::format("{} -> {}", a_cand.fileName, a_cand.referencedPreset);
            }
            return a_cand.relativeLabel.empty() ? a_cand.fileName : a_cand.relativeLabel;
        }

        std::uint32_t FeaturedNpcForPack(const Config::IdentityCatalog& a_catalog, const std::string_view a_packID)
        {
            std::uint32_t fallback = 0;
            for (const auto& npc : a_catalog.npcs) {
                if (!npc.targetResolved || npc.runtimeFormID == 0) continue;
                for (std::size_t c = 0; c < npc.candidates.size(); ++c) {
                    if (Util::EqualsASCIIFolded(npc.candidates[c].packID, a_packID)) {
                        if (npc.activeCandidateIndex.has_value() && *npc.activeCandidateIndex == c) {
                            return npc.runtimeFormID;
                        }
                        if (fallback == 0) {
                            fallback = npc.runtimeFormID;
                        }
                        break;
                    }
                }
            }
            return fallback;
        }
    }

    std::string FriendlyDisplayName(const std::string_view a_raw)
    {
        if (a_raw.empty()) {
            return {};
        }
        std::string_view view = a_raw;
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
        return out.empty() ? std::string(a_raw) : out;
    }

    std::string PlainIssueSummary(const Config::CatalogIssue& a_issue)
    {
        if (a_issue.code == "plugin_not_loaded" || a_issue.code == "target_plugin_not_loaded") {
            return a_issue.value.empty()
                ? "Requires a mod that isn't enabled."
                : std::format("Requires {}, which isn't enabled.", a_issue.value);
        }
        if (a_issue.code == "bone_slider_not_found") {
            return "Needs a face slider mod that isn't installed.";
        }
        if (a_issue.code == "texture_not_found") {
            return "Needs a makeup or skin texture mod that isn't installed.";
        }
        if (a_issue.code == "headpart_not_found" || a_issue.code == "headpart_not_valid_for_race") {
            return "Needs a hair, eye, or headpart mod that isn't installed.";
        }
        if (a_issue.code == "referenced_preset_missing") {
            return "The CharGen preset this pack points to isn't installed.";
        }
        if (a_issue.code == "target_sex_mismatch" || a_issue.code == "target_race_mismatch") {
            return "This preset doesn't match this character's body type or race.";
        }
        if (a_issue.code == "color_catalog_atom_not_found") {
            return "Uses a custom hair, eye, or skin color that isn't available.";
        }
        if (a_issue.code == "unsupported_version") {
            return "Saved in an unsupported CharGenMenu format.";
        }
        if (a_issue.code == "missing_dependency") {
            return "Preset file is missing a required mod entry.";
        }
        return "This preset couldn't load. See Technical details.";
    }

    const char* RuntimeStageLabel(const Runtime::OverlayPlan::Stage a_stage) noexcept
    {
        switch (a_stage) {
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

    ManagerViewModel::ManagerViewModel(ManagerCallbacks a_callbacks)
        : m_callbacks(std::move(a_callbacks))
    {}

    void ManagerViewModel::SetData(ManagerDataSource a_data)
    {
        ++m_dataRevision;
        m_data = std::move(a_data);
        ClampListWindow();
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
        const bool was = m_changed;
        m_changed = false;
        return was;
    }

    void ManagerViewModel::RejectChoice(const DetailChoiceRow& a_choice)
    {
        m_feedback = a_choice.enabled || a_choice.sublabel.empty() ? "That didn't work. See OSF Identity.log." : a_choice.sublabel;
        m_changed = true;
    }

    std::vector<ManagerViewModel::FlatEntry> ManagerViewModel::BuildPeopleFlatList() const
    {
        std::vector<std::size_t> attention;
        std::vector<std::size_t> nearby;
        std::vector<std::size_t> elsewhere;

        for (std::size_t i = 0; i < m_data.catalog.npcs.size(); ++i) {
            const auto& npc = m_data.catalog.npcs[i];

            if (!m_packFilter.empty()) {
                const bool inPack = std::ranges::any_of(npc.candidates, [&](const Config::CatalogCandidate& a_cand) {
                    return Util::EqualsASCIIFolded(a_cand.packID, m_packFilter);
                });
                if (!inPack) continue;
            }

            if (NpcNeedsAttention(npc, m_data.runtimeStages)) {
                attention.push_back(i);
            } else if (npc.targetResolved && m_data.nearbyBases.contains(npc.runtimeFormID)) {
                nearby.push_back(i);
            } else {
                elsewhere.push_back(i);
            }
        }

        std::vector<FlatEntry> flat;
        flat.reserve(attention.size() + nearby.size() + elsewhere.size() + 3);
        const auto appendGroup = [&](const char* a_title, const std::vector<std::size_t>& a_indices, const std::uint8_t a_group) {
            if (a_indices.empty()) return;
            flat.push_back(FlatEntry{ true, a_title, 0, a_group });
            for (const auto idx : a_indices) {
                flat.push_back(FlatEntry{ false, {}, idx, a_group });
            }
        };

        appendGroup("Needs attention", attention, 0);
        appendGroup("Nearby", nearby, 1);
        appendGroup("Elsewhere", elsewhere, 2);
        return flat;
    }

    std::size_t ManagerViewModel::SelectableListCount() const
    {
        if (m_tab == ManagerTab::kPeople) {
            const auto flat = BuildPeopleFlatList();
            std::size_t count = 0;
            for (const auto& entry : flat) {
                if (!entry.isHeader) ++count;
            }
            return count;
        }
        return m_data.catalog.packs.size();
    }

    std::size_t ManagerViewModel::SelectableIndexToFlat(const std::vector<FlatEntry>& a_flat, const std::size_t a_sel) const
    {
        std::size_t seen = 0;
        for (std::size_t i = 0; i < a_flat.size(); ++i) {
            if (!a_flat[i].isHeader) {
                if (seen == a_sel) return i;
                ++seen;
            }
        }
        return 0;
    }

    void ManagerViewModel::ClampListWindow()
    {
        const auto count = SelectableListCount();
        if (count == 0) {
            m_selectedItem = 0;
            m_flatOffset = 0;
            return;
        }
        if (m_selectedItem >= count) {
            m_selectedItem = count - 1;
        }

        std::size_t flatTotal = count;
        std::size_t selectedFlat = m_selectedItem;
        bool hasHeaderAbove = false;

        if (m_tab == ManagerTab::kPeople) {
            const auto flat = BuildPeopleFlatList();
            flatTotal = flat.size();
            selectedFlat = SelectableIndexToFlat(flat, m_selectedItem);
            hasHeaderAbove = (selectedFlat > 0 && flat[selectedFlat - 1].isHeader);
        }

        const std::size_t desiredTop = hasHeaderAbove ? (selectedFlat - 1) : selectedFlat;
        if (desiredTop < m_flatOffset) {
            m_flatOffset = desiredTop;
        } else if (selectedFlat >= m_flatOffset + kVisibleListRows) {
            m_flatOffset = selectedFlat - kVisibleListRows + 1;
        }

        const std::size_t maxOff = flatTotal > kVisibleListRows ? (flatTotal - kVisibleListRows) : 0;
        if (m_flatOffset > maxOff) {
            m_flatOffset = maxOff;
        }
    }

    std::size_t ManagerViewModel::DetailChoiceCount() const
    {
        if (m_mode != ViewMode::kDetail) {
            return 0;
        }
        if (m_tab == ManagerTab::kPeople) {
            for (const auto& npc : m_data.catalog.npcs) {
                if (!Util::EqualsASCIIFolded(npc.canonicalKey, m_detailNpcKey)) {
                    continue;
                }
                std::size_t total = 1; // toggleTechnical
                if (npc.targetResolved) {
                    total += npc.candidates.size() + 1; // candidates + Original look
                    if (npc.effectiveOverride.mode != Config::NpcOverrideMode::kAuto) {
                        ++total; // Automatic
                    }
                }
                return total;
            }
            return 0;
        }
        for (const auto& pack : m_data.catalog.packs) {
            if (Util::EqualsASCIIFolded(pack.id, m_detailPackID)) {
                return 5 + (m_data.config.packOrder.empty() ? 0u : 1u);
            }
        }
        return 0;
    }

    std::uint32_t ManagerViewModel::PreviewNpcFormID() const
    {
        if (m_mode == ViewMode::kList) {
            if (m_tab == ManagerTab::kPeople) {
                const auto flat = BuildPeopleFlatList();
                std::size_t selCount = 0;
                for (const auto& entry : flat) {
                    if (!entry.isHeader) ++selCount;
                }
                if (selCount == 0) {
                    return 0;
                }
                const auto selItem = std::min(m_selectedItem, selCount - 1);
                const auto selFlat = SelectableIndexToFlat(flat, selItem);
                if (selFlat < flat.size() && !flat[selFlat].isHeader) {
                    const auto& npc = m_data.catalog.npcs[flat[selFlat].dataIndex];
                    return npc.targetResolved ? npc.runtimeFormID : 0u;
                }
                return 0;
            }
            const auto packCount = m_data.catalog.packs.size();
            if (packCount == 0) {
                return 0;
            }
            const auto selItem = std::min(m_selectedItem, packCount - 1);
            return FeaturedNpcForPack(m_data.catalog, m_data.catalog.packs[selItem].id);
        }

        if (m_tab == ManagerTab::kPeople) {
            for (const auto& npc : m_data.catalog.npcs) {
                if (Util::EqualsASCIIFolded(npc.canonicalKey, m_detailNpcKey)) {
                    return npc.targetResolved ? npc.runtimeFormID : 0u;
                }
            }
            return 0;
        }
        for (const auto& pack : m_data.catalog.packs) {
            if (Util::EqualsASCIIFolded(pack.id, m_detailPackID)) {
                return FeaturedNpcForPack(m_data.catalog, pack.id);
            }
        }
        return 0;
    }

    void ManagerViewModel::ClampChoiceWindow()
    {
        if (m_mode != ViewMode::kDetail) {
            m_choiceSelected = 0;
            m_choiceOffset = 0;
            return;
        }
        const auto total = DetailChoiceCount();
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

    bool ManagerViewModel::ExecuteChoice(const std::size_t a_choiceIndex)
    {
        const auto snap = BuildSnapshot();
        const DetailChoiceRow* found = nullptr;
        for (const auto& c : snap.choices) {
            if (c.index == a_choiceIndex) {
                found = &c;
                break;
            }
        }
        if (!found) return false;
        if (!found->enabled) {
            RejectChoice(*found);
            return false;
        }

        if (found->command == "toggleTechnical") {
            m_showTechnical = !m_showTechnical;
            ClampChoiceWindow();
            m_changed = true;
            return true;
        }

        bool ok = false;

        if (found->command == "npcPack") {
            const auto sep = found->arg.find('|');
            if (sep != std::string::npos && m_callbacks.setNpcOverride) {
                const auto key = std::string_view(found->arg).substr(0, sep);
                const auto pack = std::string(std::string_view(found->arg).substr(sep + 1));
                ok = m_callbacks.setNpcOverride(key, Config::NpcOverride{ Config::NpcOverrideMode::kPack, pack });
            }
        } else if (found->command == "npcVanilla") {
            if (m_callbacks.setNpcOverride) {
                ok = m_callbacks.setNpcOverride(found->arg, Config::NpcOverride{ Config::NpcOverrideMode::kVanilla, {} });
            }
        } else if (found->command == "npcAuto") {
            if (m_callbacks.setNpcOverride) {
                ok = m_callbacks.setNpcOverride(found->arg, Config::NpcOverride{ Config::NpcOverrideMode::kAuto, {} });
            }
        } else if (found->command == "packToggle") {
            if (m_callbacks.togglePack) {
                ok = m_callbacks.togglePack(found->arg);
            }
        } else if (found->command == "packUp") {
            if (m_callbacks.movePack) {
                ok = m_callbacks.movePack(found->arg, -1);
            }
        } else if (found->command == "packDown") {
            if (m_callbacks.movePack) {
                ok = m_callbacks.movePack(found->arg, 1);
            }
        } else if (found->command == "packSeePeople") {
            m_packFilter = found->arg;
            m_tab = ManagerTab::kPeople;
            m_mode = ViewMode::kList;
            m_selectedItem = 0;
            m_flatOffset = 0;
            m_showTechnical = false;
            m_feedback.clear();
            ClampListWindow();
            m_changed = true;
            return true;
        } else if (found->command == "packResetOrder") {
            if (m_callbacks.resetPackOrder) {
                ok = m_callbacks.resetPackOrder();
            }
        } else if (found->command == "resetAll") {
            if (m_callbacks.resetAllOverrides) {
                ok = m_callbacks.resetAllOverrides();
            }
        }

        Refresh();
        if (!ok) {
            // The refreshed row knows why, for example a preset that failed on first use.
            const auto after = BuildSnapshot();
            const auto row = std::ranges::find_if(after.choices, [&](const DetailChoiceRow& c) {
                return c.command == found->command && c.arg == found->arg;
            });
            RejectChoice(row != after.choices.end() ? *row : *found);
        }
        return ok;
    }

    bool ManagerViewModel::HandleCommand(const std::string_view a_command, const std::string_view a_arg)
    {
        if (a_command == "tab") {
            int idx = 0;
            if (ParseInt(a_arg, idx) && (idx == 0 || idx == 1)) {
                const auto next = static_cast<ManagerTab>(idx);
                if (m_tab != next || m_mode != ViewMode::kList) {
                    m_tab = next;
                    m_mode = ViewMode::kList;
                    m_selectedItem = 0;
                    m_flatOffset = 0;
                    m_showTechnical = false;
                    m_feedback.clear();
                    ClampListWindow();
                    m_changed = true;
                }
                return true;
            }
            return false;
        }

        if (a_command == "toggleTab") {
            m_tab = (m_tab == ManagerTab::kPeople) ? ManagerTab::kPacks : ManagerTab::kPeople;
            m_mode = ViewMode::kList;
            m_selectedItem = 0;
            m_flatOffset = 0;
            m_showTechnical = false;
            m_feedback.clear();
            ClampListWindow();
            m_changed = true;
            return true;
        }

        if (a_command == "back") {
            if (m_mode == ViewMode::kDetail) {
                m_mode = ViewMode::kList;
                m_showTechnical = false;
                m_feedback.clear();
                ClampListWindow();
                m_changed = true;
                return true;
            }
            if (!m_packFilter.empty()) {
                m_packFilter.clear();
                m_selectedItem = 0;
                m_flatOffset = 0;
                ClampListWindow();
                m_changed = true;
                return true;
            }
            return false; // signals caller to close the menu
        }

        if (a_command == "clearPackFilter") {
            if (!m_packFilter.empty()) {
                m_packFilter.clear();
                m_selectedItem = 0;
                m_flatOffset = 0;
                ClampListWindow();
                m_changed = true;
            }
            return true;
        }

        if (a_command == "toggleTechnical") {
            if (m_mode == ViewMode::kDetail) {
                m_showTechnical = !m_showTechnical;
                ClampChoiceWindow();
                m_changed = true;
                return true;
            }
            return false;
        }

        if (a_command == "hoverRow") {
            int idx = 0;
            if (m_mode == ViewMode::kList && ParseInt(a_arg, idx) && idx >= 0) {
                const auto total = SelectableListCount();
                if (static_cast<std::size_t>(idx) < total && m_selectedItem != static_cast<std::size_t>(idx)) {
                    m_selectedItem = static_cast<std::size_t>(idx);
                    m_changed = true;
                    return true;
                }
            }
            return false;
        }

        if (a_command == "openRow") {
            int idx = 0;
            if (m_mode == ViewMode::kList && ParseInt(a_arg, idx) && idx >= 0) {
                const auto total = SelectableListCount();
                if (static_cast<std::size_t>(idx) < total) {
                    m_selectedItem = static_cast<std::size_t>(idx);
                    ClampListWindow();
                    return HandleCommand("activate", "");
                }
            }
            return false;
        }

        if (a_command == "scroll") {
            int delta = 0;
            if (!ParseInt(a_arg, delta) || delta == 0) return false;
            if (m_mode == ViewMode::kList) {
                const std::size_t flatTotal = (m_tab == ManagerTab::kPeople)
                    ? BuildPeopleFlatList().size()
                    : m_data.catalog.packs.size();
                if (flatTotal <= kVisibleListRows) return false;
                const auto maxOff = flatTotal - kVisibleListRows;
                const auto next = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(
                    static_cast<std::ptrdiff_t>(m_flatOffset) + delta,
                    0,
                    static_cast<std::ptrdiff_t>(maxOff)));
                if (next != m_flatOffset) {
                    m_flatOffset = next;
                    m_changed = true;
                    return true;
                }
            } else {
                const auto visible = VisibleDetailChoiceLimit();
                const auto total = DetailChoiceCount();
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

        if (a_command == "move") {
            int delta = 0;
            if (!ParseInt(a_arg, delta) || delta == 0) return false;
            if (m_mode == ViewMode::kList) {
                const auto total = SelectableListCount();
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
                const auto total = DetailChoiceCount();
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

        if (a_command == "activate") {
            if (m_mode == ViewMode::kList) {
                if (m_tab == ManagerTab::kPeople) {
                    const auto flat = BuildPeopleFlatList();
                    const auto selFlat = SelectableIndexToFlat(flat, m_selectedItem);
                    if (selFlat < flat.size() && !flat[selFlat].isHeader) {
                        const auto& npc = m_data.catalog.npcs[flat[selFlat].dataIndex];
                        m_detailNpcKey = npc.canonicalKey;
                        m_mode = ViewMode::kDetail;
                        m_choiceSelected = 0;
                        m_choiceOffset = 0;
                        m_showTechnical = false;
                        m_feedback.clear();
                        ClampChoiceWindow();
                        m_changed = true;
                        return true;
                    }
                } else {
                    if (m_selectedItem < m_data.catalog.packs.size()) {
                        m_detailPackID = m_data.catalog.packs[m_selectedItem].id;
                        m_mode = ViewMode::kDetail;
                        m_choiceSelected = 0;
                        m_choiceOffset = 0;
                        m_showTechnical = false;
                        m_feedback.clear();
                        ClampChoiceWindow();
                        m_changed = true;
                        return true;
                    }
                }
                return false;
            }
            ClampChoiceWindow();
            return ExecuteChoice(m_choiceSelected);
        }

        if (a_command == "hoverChoice") {
            int idx = 0;
            if (m_mode == ViewMode::kDetail && ParseInt(a_arg, idx) && idx >= 0) {
                const auto next = static_cast<std::size_t>(idx);
                if (next != m_choiceSelected && next < DetailChoiceCount()) {
                    m_choiceSelected = next;
                    m_feedback.clear();
                    m_changed = true;
                    return true;
                }
            }
            return false;
        }

        if (a_command == "clickChoice") {
            int idx = 0;
            if (m_mode == ViewMode::kDetail && ParseInt(a_arg, idx) && idx >= 0) {
                const auto next = static_cast<std::size_t>(idx);
                if (next < DetailChoiceCount()) {
                    m_choiceSelected = next;
                    ClampChoiceWindow();
                    return ExecuteChoice(next);
                }
            }
            return false;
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

        for (const auto& npc : m_data.catalog.npcs) {
            if (NpcNeedsAttention(npc, m_data.runtimeStages)) ++snap.attentionCount;
            if (npc.targetResolved && m_data.nearbyBases.contains(npc.runtimeFormID)) ++snap.nearbyCount;
        }

        if (!m_feedback.empty()) {
            snap.feedbackBanner = m_feedback;
            snap.feedbackIsError = true;
        } else if (!m_data.failures.empty()) {
            snap.feedbackBanner = "Some looks could not be applied. See OSF Identity.log.";
            snap.feedbackIsError = true;
        } else if (!m_data.statusBanner.empty()) {
            snap.feedbackBanner = m_data.statusBanner;
            snap.feedbackIsError = !m_data.runtimeOperational;
        }

        const auto populatePreviewFromNpc = [&](const Config::CatalogNpc& a_npc) {
            snap.previewNpcFormID = a_npc.targetResolved ? a_npc.runtimeFormID : 0u;
            snap.previewNpcName = a_npc.displayName;
            const auto id = a_npc.runtimeFormID;
            if (const auto failure = m_data.failures.find(id); failure != m_data.failures.end()) {
                using enum Runtime::AppearanceError;
                snap.feedbackIsError = true;
                snap.previewLookName = "Needs attention";
                if (failure->second == kIncomplete) {
                    snap.feedbackBanner = a_npc.displayName + ": Appearance may be incomplete. Restart Starfield.";
                } else if (failure->second == kCloneRestore) {
                    snap.feedbackBanner = a_npc.displayName + ": Some copies could not be updated. Restart Starfield.";
                } else {
                    const auto look = a_npc.activeCandidateIndex ?
                        FriendlyDisplayName(a_npc.candidates[*a_npc.activeCandidateIndex].packID) :
                        a_npc.SelectionFailed(m_data.config) ? "the selected pack" : "Original look";
                    snap.feedbackBanner = a_npc.displayName + ": Couldn't apply " + look + ". See OSF Identity.log.";
                }
                return;
            }
            if (const auto stage = m_data.runtimeStages.find(id);
                stage != m_data.runtimeStages.end() && stage->second == Runtime::OverlayPlan::Stage::Disabled) {
                snap.feedbackIsError = true;
                snap.feedbackBanner = a_npc.displayName + ": Appearance update failed. See OSF Identity.log.";
                snap.previewLookName = "Needs attention";
                return;
            }
            if (a_npc.activeCandidateIndex.has_value()) {
                const auto& win = a_npc.candidates[*a_npc.activeCandidateIndex];
                snap.previewLookName = FriendlyDisplayName(win.packID);
                snap.previewHasAvmPending = win.avmLayerCount > 0 &&
                    (m_data.pendingReconcileBases.contains(a_npc.runtimeFormID) ||
                     !m_data.runtimeStages.contains(a_npc.runtimeFormID) ||
                     m_data.runtimeStages.at(a_npc.runtimeFormID) != Runtime::OverlayPlan::Stage::Ready);
            } else if (a_npc.effectiveOverride.mode == Config::NpcOverrideMode::kVanilla) {
                snap.previewLookName = "Original look";
            } else if (NpcNeedsAttention(a_npc, m_data.runtimeStages)) {
                snap.previewLookName = "Needs attention";
            } else {
                snap.previewLookName = "Original look";
            }
        };

        if (m_mode == ViewMode::kList) {
            if (m_tab == ManagerTab::kPeople) {
                const auto flat = BuildPeopleFlatList();
                snap.flatTotal = flat.size();
                snap.flatOffset = std::min(m_flatOffset, flat.size());

                std::size_t selCount = 0;
                for (const auto& f : flat) {
                    if (!f.isHeader) ++selCount;
                }
                snap.selectableCount = selCount;
                snap.selectedItem = selCount > 0 ? std::min(m_selectedItem, selCount - 1) : 0;

                if (selCount == 0) {
                    snap.emptyTitle = m_data.catalog.npcs.empty() ? "No appearance packs installed" : "No people in this pack";
                    snap.emptySubtitle = m_data.catalog.npcs.empty()
                        ? "Install one with your mod manager, then restart Starfield."
                        : "Clear the pack filter to view everyone.";
                } else {
                    const auto selFlat = SelectableIndexToFlat(flat, snap.selectedItem);
                    if (selFlat < flat.size() && !flat[selFlat].isHeader) {
                        const auto& selected = m_data.catalog.npcs[flat[selFlat].dataIndex];
                        populatePreviewFromNpc(selected);
                        if (NpcNeedsAttention(selected, m_data.runtimeStages)) {
                            snap.attentionBanner = NpcProblem(selected);
                        }
                    }
                }

                // Build windowed rows including inline section headers.
                std::size_t runningItemIdx = 0;
                for (std::size_t i = 0; i < flat.size(); ++i) {
                    const auto& entry = flat[i];
                    const std::size_t thisItemIdx = runningItemIdx;
                    if (!entry.isHeader) ++runningItemIdx;

                    if (i < snap.flatOffset || i >= snap.flatOffset + kVisibleListRows) {
                        continue;
                    }

                    if (entry.isHeader) {
                        snap.rows.push_back(SidebarRow{
                            .isHeader = true,
                            .flatIndex = i,
                            .title = entry.headerTitle
                        });
                        continue;
                    }

                    const auto& npc = m_data.catalog.npcs[entry.dataIndex];
                    const bool attention = (entry.groupKind == 0);

                    SidebarRow row{};
                    row.isHeader = false;
                    row.flatIndex = i;
                    row.itemIndex = thisItemIdx;
                    row.title = npc.displayName;
                    row.selected = (thisItemIdx == snap.selectedItem);
                    row.needsAttention = attention;

                    if (attention) {
                        const auto failedPack = FirstFailedPackLabel(npc);
                        row.subtitle = failedPack.empty()
                            ? "Preset can't load"
                            : std::format("{} can't load", failedPack);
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
                snap.flatTotal = packCount;
                snap.flatOffset = std::min(m_flatOffset, packCount);
                snap.selectableCount = packCount;
                snap.selectedItem = packCount == 0 ? 0 : std::min(m_selectedItem, packCount - 1);

                if (packCount == 0) {
                    snap.emptyTitle = "No appearance packs installed";
                    snap.emptySubtitle = "Install one with your mod manager, then restart Starfield.";
                } else {
                    const auto& selectedPack = m_data.catalog.packs[snap.selectedItem];
                    if (selectedPack.enabled) {
                        snap.attentionBanner = PackProblem(selectedPack);
                    }
                    if (const auto featID = FeaturedNpcForPack(m_data.catalog, selectedPack.id); featID != 0) {
                        for (const auto& npc : m_data.catalog.npcs) {
                            if (npc.runtimeFormID == featID) {
                                populatePreviewFromNpc(npc);
                                break;
                            }
                        }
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
                    } else if (pack.failedCount > 0 || pack.issueCount > 0) {
                        const auto issueTotal = std::max(pack.failedCount, pack.issueCount);
                        row.subtitle = std::format("{} {} Ã‚Â· {} can't load",
                            pack.activeCount, pack.activeCount == 1 ? "person" : "people",
                            issueTotal);
                        row.subtitleKind = StatusKind::kWarning;
                        row.rightTag = std::format("#{}", pack.priorityIndex + 1);
                        row.rightTagKind = StatusKind::kWarning;
                    } else {
                        row.subtitle = pack.shadowedCount > 0
                            ? std::format("{} active Ã‚Â· {} overridden", pack.activeCount, pack.shadowedCount)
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

        // kDetail mode (inside the left sidebar, keeping the 3D portrait front and center!)
        if (m_tab == ManagerTab::kPeople) {
            snap.backLabel = "People";
            const Config::CatalogNpc* npcPtr = nullptr;
            for (const auto& npc : m_data.catalog.npcs) {
                if (Util::EqualsASCIIFolded(npc.canonicalKey, m_detailNpcKey)) {
                    npcPtr = &npc;
                    break;
                }
            }
            if (!npcPtr) {
                snap.detailTitle = "Character not found";
                return snap;
            }
            const auto& npc = *npcPtr;
            populatePreviewFromNpc(npc);

            const bool attention = NpcNeedsAttention(npc, m_data.runtimeStages);
            const bool nearby = npc.targetResolved && m_data.nearbyBases.contains(npc.runtimeFormID);
            snap.detailTitle = npc.displayName;
            if (attention) {
                snap.detailSubtitle = "Needs attention";
                snap.detailSubtitleKind = StatusKind::kWarning;
                snap.attentionBanner = NpcProblem(npc);
            } else if (nearby) {
                snap.detailSubtitle = "Nearby";
                snap.detailSubtitleKind = StatusKind::kActive;
            } else {
                snap.detailSubtitle = "Elsewhere";
                snap.detailSubtitleKind = StatusKind::kMuted;
            }

            if (npc.targetResolved) {
                snap.choicesHeading = "Look";
                for (std::size_t c = 0; c < npc.candidates.size(); ++c) {
                    const auto& cand = npc.candidates[c];
                    const bool isWinner = npc.activeCandidateIndex.has_value() && *npc.activeCandidateIndex == c;
                    const bool disabledPack = m_data.config.IsPackDisabled(cand.packID);
                    const bool failed = cand.IsFailed();

                    std::string sub = FriendlyPresetSublabel(cand);
                    if (failed && !cand.issues.empty()) {
                        sub = PlainIssueSummary(cand.issues.front());
                    } else if (disabledPack) {
                        sub = "Turn this pack on in Packs first.";
                    }

                    snap.choices.push_back(DetailChoiceRow{
                        .command = "npcPack",
                        .arg = npc.canonicalKey + "|" + cand.packID,
                        .label = FriendlyDisplayName(cand.packID),
                        .sublabel = std::move(sub),
                        .rightTag = isWinner ? "" : (failed ? "Can't load" : (disabledPack ? "Pack off" : "")),
                        .kind = isWinner ? StatusKind::kActive
                            : (failed ? StatusKind::kWarning : StatusKind::kMuted),
                        .active = isWinner,
                        .enabled = !disabledPack && !failed
                    });
                }

                const bool isVanilla = npc.effectiveOverride.mode == Config::NpcOverrideMode::kVanilla;
                snap.choices.push_back(DetailChoiceRow{
                    .command = "npcVanilla",
                    .arg = npc.canonicalKey,
                    .label = "Original look",
                    .rightTag = "",
                    .kind = isVanilla ? StatusKind::kActive : StatusKind::kMuted,
                    .active = isVanilla,
                    .enabled = true
                });

                if (npc.effectiveOverride.mode != Config::NpcOverrideMode::kAuto) {
                    snap.choices.push_back(DetailChoiceRow{
                        .command = "npcAuto",
                        .arg = npc.canonicalKey,
                        .label = "Automatic",
                        .sublabel = "Uses your pack order.",
                        .rightTag = "",
                        .kind = StatusKind::kNeutral,
                        .active = false,
                        .enabled = true
                    });
                }
            }

            // Selectable Technical details toggle (gamepad/keyboard/mouse reachable).
            if (snap.choicesHeading.empty()) {
                snap.choicesHeading = "Details";
            }
            snap.choices.push_back(DetailChoiceRow{
                .command = "toggleTechnical",
                .arg = {},
                .label = "Technical details",
                .rightTag = m_showTechnical ? "Hide" : "Show",
                .kind = StatusKind::kInfo,
                .active = m_showTechnical,
                .enabled = true,
                .isTechnical = true
            });

            // Hidden technical details (only rendered when user expands "Technical details").
            snap.hasTechnical = true;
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
                snap.technicalRows.push_back({ "Pack folder", win.packID });
                snap.technicalRows.push_back({ "Preset file", TechPresetPath(win) });
                if (win.parsed) {
                    snap.technicalRows.push_back({ "Layers / Parts", std::format("{}  Ã‚Â·  {} AVM  Ã‚Â·  {} headparts",
                        win.format, win.avmLayerCount, win.headPartCount) });
                }
            }
            if (const auto stIt = m_data.runtimeStages.find(npc.runtimeFormID); stIt != m_data.runtimeStages.end()) {
                snap.technicalRows.push_back({ "Runtime state", RuntimeStageLabel(stIt->second) });
            }
            if (const auto* issue = FirstNpcIssue(npc)) {
                snap.technicalRows.push_back({ "Error code", issue->code });
                const auto valuesSummary = SummarizeIssueValues(npc, issue->code);
                if (!valuesSummary.empty()) {
                    snap.technicalRows.push_back({
                        issue->code == "bone_slider_not_found" ? "Missing IDs" : "Missing item",
                        valuesSummary
                    });
                }
                snap.technicalRows.push_back({ "Detail", issue->message });
            }
        } else {
            snap.backLabel = "Packs";
            const Config::CatalogPack* packPtr = nullptr;
            for (const auto& p : m_data.catalog.packs) {
                if (Util::EqualsASCIIFolded(p.id, m_detailPackID)) {
                    packPtr = &p;
                    break;
                }
            }
            if (!packPtr) {
                snap.detailTitle = "Pack not found";
                return snap;
            }
            const auto& pack = *packPtr;
            if (const auto featID = FeaturedNpcForPack(m_data.catalog, pack.id); featID != 0) {
                for (const auto& npc : m_data.catalog.npcs) {
                    if (npc.runtimeFormID == featID) {
                        populatePreviewFromNpc(npc);
                        break;
                    }
                }
            }

            snap.detailTitle = FriendlyDisplayName(pack.id);
            snap.detailSubtitle = std::format("Priority #{} of {}  Ã‚Â·  {}", pack.priorityIndex + 1, m_data.catalog.packs.size(),
                pack.enabled ? std::format("{} active", pack.activeCount) : "Turned off");
            snap.detailSubtitleKind = pack.enabled ? StatusKind::kMuted : StatusKind::kWarning;

            snap.attentionBanner = PackProblem(pack);

            snap.choicesHeading = "Options";
            snap.choices.push_back(DetailChoiceRow{
                .command = "packToggle",
                .arg = pack.id,
                .label = "Use this pack",
                .rightTag = pack.enabled ? "On" : "Off",
                .kind = pack.enabled ? StatusKind::kActive : StatusKind::kMuted,
                .active = pack.enabled,
                .enabled = true
            });
            snap.choices.push_back(DetailChoiceRow{
                .command = "packUp",
                .arg = pack.id,
                .label = "Move up",
                .sublabel = pack.priorityIndex > 0 ? "Higher packs win conflicts." : "Already at the top.",
                .rightTag = "",
                .kind = StatusKind::kNeutral,
                .enabled = pack.priorityIndex > 0
            });
            snap.choices.push_back(DetailChoiceRow{
                .command = "packDown",
                .arg = pack.id,
                .label = "Move down",
                .sublabel = pack.priorityIndex + 1 < m_data.catalog.packs.size() ? "Higher packs win conflicts." : "Already at the bottom.",
                .rightTag = "",
                .kind = StatusKind::kNeutral,
                .enabled = pack.priorityIndex + 1 < m_data.catalog.packs.size()
            });
            snap.choices.push_back(DetailChoiceRow{
                .command = "packSeePeople",
                .arg = pack.id,
                .label = "Show people",
                .sublabel = pack.totalEntries > 0 ? "" : "No people in this pack.",
                .rightTag = std::to_string(pack.totalEntries),
                .kind = StatusKind::kInfo,
                .enabled = pack.totalEntries > 0
            });
            if (!m_data.config.packOrder.empty()) {
                snap.choices.push_back(DetailChoiceRow{
                    .command = "packResetOrder",
                    .arg = {},
                    .label = "Reset pack order",
                    .sublabel = "Sorts packs by name.",
                    .rightTag = "",
                    .kind = StatusKind::kNeutral,
                    .enabled = true
                });
            }

            snap.choices.push_back(DetailChoiceRow{
                .command = "toggleTechnical",
                .arg = {},
                .label = "Technical details",
                .rightTag = m_showTechnical ? "Hide" : "Show",
                .kind = StatusKind::kInfo,
                .active = m_showTechnical,
                .enabled = true,
                .isTechnical = true
            });

            snap.hasTechnical = true;
            snap.technicalRows.push_back({ "Folder name", pack.id });
            snap.technicalRows.push_back({ "Entries", std::format("{} total  Ã‚Â·  {} active  Ã‚Â·  {} overridden  Ã‚Â·  {} failed",
                pack.totalEntries, pack.activeCount, pack.shadowedCount, pack.failedCount) });
            for (const auto& issue : m_data.catalog.CollectAllIssues()) {
                if (Util::EqualsASCIIFolded(issue.packID, pack.id)) {
                    snap.technicalRows.push_back({ issue.code, issue.fileLabel.empty() ? issue.message : issue.fileLabel });
                    if (snap.technicalRows.size() >= 6) break;
                }
            }
        }

        const auto visibleLimit = VisibleDetailChoiceLimit();
        snap.choiceTotal = snap.choices.size();
        const auto selIdx = snap.choices.empty() ? 0 : std::min(m_choiceSelected, snap.choices.size() - 1);
        for (std::size_t i = 0; i < snap.choices.size(); ++i) {
            snap.choices[i].index = i;
            snap.choices[i].selected = (i == selIdx);
        }
        if (snap.choices.size() > visibleLimit) {
            const auto maxOff = snap.choices.size() - visibleLimit;
            const auto off = std::min(m_choiceOffset, maxOff);
            snap.choiceOffset = off;
            snap.choices = std::vector<DetailChoiceRow>(
                std::make_move_iterator(snap.choices.begin() + static_cast<std::ptrdiff_t>(off)),
                std::make_move_iterator(snap.choices.begin() + static_cast<std::ptrdiff_t>(std::min(snap.choices.size(), off + visibleLimit))));
        }

        return snap;
    }
}
