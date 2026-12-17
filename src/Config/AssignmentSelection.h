#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace Config
{
    struct ManagerConfig;

    struct ResolvedAssignmentIdentity
    {
        std::uint32_t baseFormID{ 0 };
        std::string packID;
        std::string plugin;
        std::uint32_t localFormID{ 0 };
    };

    struct AssignmentSelectionResult
    {
        static constexpr std::size_t kNoWinner = (std::numeric_limits<std::size_t>::max)();

        std::vector<std::size_t> winnerIndices;
        std::vector<std::size_t> winnerForCandidate;
    };

    AssignmentSelectionResult SelectAlphabeticalAssignments(std::span<const ResolvedAssignmentIdentity> a_candidates);

    // Selects winners using custom pack order, disabled packs, and per-NPC overrides.
    // Candidates for disabled packs or NPCs forced to Vanilla map to kNoWinner.
    AssignmentSelectionResult SelectConfiguredAssignments(
        std::span<const ResolvedAssignmentIdentity> a_candidates,
        const ManagerConfig& a_config);
}
