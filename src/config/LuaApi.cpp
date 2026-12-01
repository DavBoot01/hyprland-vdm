#include "config/LuaApi.hpp"

#include "config/LuaReader.hpp"
#include "hypr/HyprlandUtils.hpp"
#include "log/LoggerFacade.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <format>
#include <string>

namespace VDM::Lua {

namespace {

SDeclarations g_declarations;

/** @brief "file:line:" of the Lua code calling the current C function. */
std::string callerLocation(lua_State *L) {
    luaL_where(L, 1);
    std::string where = lua_tostring(L, -1);
    lua_pop(L, 1);
    return where;
}

/**
 * @brief Body of hl.plugin.vdm.desktops(spec).
 *
 * Configuration errors go to Hyprland's error overlay and do not stop the parse, as for
 * Hyprland's own functions. Misuse outside the parse is a Lua error: the message is pushed
 * and false returned, so that the caller raises it once every C++ object is destroyed
 * (lua_error does not unwind C++ frames).
 */
bool desktopsImpl(lua_State *L) {
    constexpr std::string_view FN = "hl.plugin.vdm.desktops";
    auto &hypr = CHyprlandUtils::get();

    if (!hypr.isParsingConfig()) {
        lua_pushstring(L, std::format("{}: configuration function, call it from the "
                                      "configuration file",
                                      FN)
                              .c_str());
        return false;
    }

    const auto where = callerLocation(L);
    const auto report = [&](std::string_view message) {
        g_declarations.hasErrors = true;
        hypr.reportConfigError(std::format("{} {}: {}", where, FN, message));
    };

    if (g_declarations.desktops) {
        report("called more than once");
        return true;
    }

    auto config = readDesktops(L, 1);
    if (!config) {
        for (const auto &error : config.error())
            report(error);
        return true;
    }

    g_declarations.desktops = std::move(*config);
    return true;
}

int luaDesktops(lua_State *L) {
    bool ok = false;
    try {
        ok = desktopsImpl(L);
    } catch (const std::exception &e) {
        lua_pushfstring(L, "hl.plugin.vdm.desktops: internal error: %s", e.what());
    } catch (...) {
        lua_pushstring(L, "hl.plugin.vdm.desktops: internal error");
    }
    if (!ok)
        return lua_error(L);
    return 0;
}

} // namespace

void registerFunctions() {
    if (!CHyprlandUtils::get().addLuaFunction("desktops", &luaDesktops))
        AppLog::logError("failed to register hl.plugin.vdm.desktops");
}

void resetDeclarations() {
    g_declarations = {};
}

const SDeclarations &declarations() {
    return g_declarations;
}

} // namespace VDM::Lua
