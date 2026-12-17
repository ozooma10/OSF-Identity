#pragma once

#include "Config.h"
#include "Preset.h"
#include "Resolver.h"

#include <memory>
#include <string>
#include <unordered_map>

namespace Config
{
    struct PreparedAssignment
    {
        Target target;
        std::string packID;
        std::string presetLabel;
        std::shared_ptr<const AppearancePreset> preset;
        ResolvedAppearanceDependencies dependencies;
    };

    using PreparedAssignmentMap = std::unordered_map<RE::TESFormID, std::shared_ptr<const PreparedAssignment>>;
}
