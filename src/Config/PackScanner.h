#pragma once

#include "PreparedAssignment.h"

namespace Config
{
    class PluginLookupCache;

    std::filesystem::path DefaultPacksDirectory();
    RE::TESNPC* ResolveTarget(const Target& a_target, const RE::TESDataHandler* a_handler);
    RE::TESNPC* ResolveTarget(const Target& a_target, const PluginLookupCache& a_plugins);
    PreparedAssignmentMap RunScan(const std::filesystem::path& a_packsRoot);
}
