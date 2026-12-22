#pragma once

#include "Config/IdentityCatalog.h"
#include "Config/StudioStore.h"
#include "OverlayPlan.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace Runtime
{
    struct ServiceSnapshot
    {
        Config::IdentityCatalog catalog;
        Config::ManagerConfig config;
        std::unordered_map<std::uint32_t, OverlayPlan::Stage> runtimeStages;
        std::unordered_map<std::uint32_t, AppearanceError> failures;
        std::unordered_set<std::uint32_t> nearbyBases;
        std::unordered_set<std::uint32_t> pendingReconcileBases;
        std::size_t pendingLiveChanges{ 0 };
        bool runtimeOperational{ false };
        std::string statusBanner;
        std::shared_ptr<const Config::AsyncManagerConfigWriter> configWriter;
        std::shared_ptr<const Config::AsyncStudioPresetWriter> studioWriter;
    };
}
