#pragma once

/**
 * @file LuaReader.hpp
 * @brief Reads the plugin's Lua declarations into plain structs.
 *
 * Only the Lua C API is used here, no Hyprland header: the readers are unit-tested
 * against a real Lua state.
 */

#include "core/Scratchpads.hpp"
#include "core/AppRules.hpp"
#include "core/DesktopsConfig.hpp"
#include "core/MonitorConfig.hpp"

#include <expected>
#include <string>
#include <vector>

struct lua_State;

namespace VDM::Lua {

/**
 * @brief Reads the vdm.desktops() table at stack index @p index.
 *
 * Unknown fields and wrong types are errors, as well as everything validate() reports.
 * The stack is left as it was.
 *
 * @return The settings, or one message per problem ("field 'count': must be …").
 */
std::expected<SDesktopsConfig, std::vector<std::string>> readDesktops(lua_State *L, int index);

/**
 * @brief Reads a desktop's properties (vdm.desktop's spec, vdm.set_properties): layout,
 *        layout_opts, gaps_in, gaps_out, border_size, no_rounding, no_shadow, decorate,
 *        wallpaper ("~/" expanded with $HOME). Unknown fields are errors.
 */
std::expected<SDesktopProperties, std::vector<std::string>> readProperties(lua_State *L, int index);

/** @brief Reads the vdm.output() spec table; the name and cross-checks are the caller's. */
std::expected<SOutputDecl, std::vector<std::string>> readOutput(lua_State *L, int index);

/** @brief Reads the vdm.profile() spec table; the name and cross-checks are the caller's. */
std::expected<SProfileDecl, std::vector<std::string>> readProfile(lua_State *L, int index);

/** @brief Reads the vdm.defaults() table at stack index @p index; same rules. */
std::expected<SDefaultsConfig, std::vector<std::string>> readDefaults(lua_State *L, int index);

/**
 * @brief Reads the vdm.app_rule() spec table: match (required, values as strings), desktop
 *        (required), at most one of slot, output and group, follow, name. Cross-checks are
 *        the caller's (validateAppRule).
 */
std::expected<SAppRule, std::vector<std::string>> readAppRule(lua_State *L, int index);

/**
 * @brief Reads vdm.scratchpad's spec table (nil: no field): exec, a non-empty command. The
 *        name and its uniqueness are the caller's.
 */
std::expected<SScratchpadSpec, std::vector<std::string>> readScratchpad(lua_State *L, int index);

/** @brief Options of vdm.exec: desktop, at most one of slot, output and group, follow. */
struct SPlacementSpec {
    std::optional<int> desktop; ///< nullopt: the active desktop of the target's group
    SAppTarget target;
    bool follow = false;
};

/** @brief Reads vdm.exec's options table (nil: all defaults). */
std::expected<SPlacementSpec, std::vector<std::string>> readPlacement(lua_State *L, int index);

} // namespace VDM::Lua
