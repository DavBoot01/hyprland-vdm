#pragma once

/**
 * @file LuaApi.hpp
 * @brief The hl.plugin.vdm Lua functions and the declarations they collect.
 */

#include "core/AppRules.hpp"
#include "core/DesktopsConfig.hpp"
#include "core/MonitorConfig.hpp"
#include "core/Scratchpads.hpp"

#include <optional>

namespace VDM::Lua {

/** @brief What the last configuration parse declared. */
struct SDeclarations {
    std::optional<SDesktopsConfig> desktops; ///< nullopt: vdm.desktops() not called.
    std::optional<SDefaultsConfig> defaults; ///< nullopt: vdm.defaults() not called.
    std::vector<SOutputDecl> outputs;        ///< vdm.output, in declaration order.
    std::vector<SProfileDecl> profiles;      ///< vdm.profile, in declaration order.
    std::vector<SAppRule> appRules;          ///< vdm.app_rule, in declaration order.
    std::vector<SScratchpadSpec> scratchpads; ///< vdm.scratchpad, in declaration order (v0.10).
    bool hasErrors = false;                  ///< Some declaration was invalid.
};

/** @brief Registers the hl.plugin.vdm functions. Hyprland removes them on unload. */
void registerFunctions();

/** @brief Forgets the declarations: call when a configuration reload starts. */
void resetDeclarations();

/** @brief Declarations collected since the last resetDeclarations(). */
const SDeclarations &declarations();

} // namespace VDM::Lua
