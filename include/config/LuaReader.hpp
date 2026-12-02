#pragma once

/**
 * @file LuaReader.hpp
 * @brief Reads the plugin's Lua declarations into plain structs.
 *
 * Only the Lua C API is used here, no Hyprland header: the readers are unit-tested
 * against a real Lua state.
 */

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

/** @brief Reads the vdm.output() spec table; the name and cross-checks are the caller's. */
std::expected<SOutputDecl, std::vector<std::string>> readOutput(lua_State *L, int index);

/** @brief Reads the vdm.profile() spec table; the name and cross-checks are the caller's. */
std::expected<SProfileDecl, std::vector<std::string>> readProfile(lua_State *L, int index);

/** @brief Reads the vdm.defaults() table at stack index @p index; same rules. */
std::expected<SDefaultsConfig, std::vector<std::string>> readDefaults(lua_State *L, int index);

} // namespace VDM::Lua
