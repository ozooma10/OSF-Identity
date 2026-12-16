#pragma once

#include "PreparedAssignment.h"

namespace Config
{
    std::filesystem::path DefaultPacksDirectory();
    RE::TESNPC* ResolveTarget(const Target& a_target, const RE::TESDataHandler* a_handler);
    PreparedAssignmentMap RunScan(const std::filesystem::path& a_packsRoot);
}
