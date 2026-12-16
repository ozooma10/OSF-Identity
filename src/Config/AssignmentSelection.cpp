#include "AssignmentSelection.h"

#include "Util/String.h"

#include <algorithm>
#include <array>

namespace Config
{
    namespace
    {
        [[nodiscard]] bool IdentityLess(const ResolvedAssignmentIdentity& a_left, const ResolvedAssignmentIdentity& a_right) noexcept
        {
            if (const int cmp = Util::CompareASCIIFolded(a_left.packID, a_right.packID); cmp != 0) {
                return cmp < 0;
            }
            if (a_left.packID != a_right.packID) {
                return a_left.packID < a_right.packID;
            }

            if (const int cmp = Util::CompareASCIIFolded(a_left.plugin, a_right.plugin); cmp != 0) {
                return cmp < 0;
            }
            if (a_left.plugin != a_right.plugin) {
                return a_left.plugin < a_right.plugin;
            }
            return a_left.localFormID < a_right.localFormID;
        }

        struct CandidateKey
        {
            std::uint32_t baseFormID;
            std::size_t index;
        };
    }

    AssignmentSelectionResult SelectAlphabeticalAssignments(const std::span<const ResolvedAssignmentIdentity> a_candidates)
    {
        AssignmentSelectionResult result;
        const auto count = a_candidates.size();
        if (count == 0) {
            return result;
        }

        constexpr std::size_t kStackCapacity = 64;
        std::array<CandidateKey, kStackCapacity> stackBuffer;
        std::vector<CandidateKey> heapBuffer;
        std::span<CandidateKey> keys;
        if (count <= kStackCapacity) {
            keys = std::span<CandidateKey>{ stackBuffer.data(), count };
        } else {
            heapBuffer.resize(count);
            keys = heapBuffer;
        }

        for (std::size_t i = 0; i < count; ++i) {
            keys[i] = CandidateKey{ a_candidates[i].baseFormID, i };
        }

        std::ranges::sort(keys, [](const CandidateKey& a_left, const CandidateKey& a_right) noexcept {
            return a_left.baseFormID != a_right.baseFormID
                ? a_left.baseFormID < a_right.baseFormID
                : a_left.index < a_right.index;
        });

        result.winnerForCandidate.resize(count);
        result.winnerIndices.reserve(count);

        for (std::size_t groupStart = 0; groupStart < count;) {
            const auto baseFormID = keys[groupStart].baseFormID;
            std::size_t winner = keys[groupStart].index;
            std::size_t groupEnd = groupStart + 1;
            for (; groupEnd < count && keys[groupEnd].baseFormID == baseFormID; ++groupEnd) {
                const auto index = keys[groupEnd].index;
                if (IdentityLess(a_candidates[index], a_candidates[winner])) {
                    winner = index;
                }
            }
            result.winnerIndices.push_back(winner);
            for (std::size_t k = groupStart; k < groupEnd; ++k) {
                result.winnerForCandidate[keys[k].index] = winner;
            }
            groupStart = groupEnd;
        }
        return result;
    }
}
