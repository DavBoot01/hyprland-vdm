#include "config/LuaApi.hpp"

#include "config/LuaReader.hpp"
#include "hypr/HyprlandUtils.hpp"
#include "ipc/Queries.hpp"
#include "log/LoggerFacade.hpp"
#include "manager/VirtualDesktopManager.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <format>
#include <string>

namespace VDM::Lua {

namespace {

SDeclarations g_declarations;

/** @brief Returned by an implementation after pushing an error message. */
constexpr int RAISE = -1;

/** @brief Pushes "hl.plugin.vdm.<fn>: <message>" and returns RAISE. */
int raise(lua_State *L, std::string_view fn, std::string_view message) {
    const auto text = std::format("hl.plugin.vdm.{}: {}", fn, message);
    lua_pushlstring(L, text.data(), text.size());
    return RAISE;
}

/**
 * @brief Entry point for a Lua function implemented by @p Impl.
 *
 * @p Impl returns the number of results, or RAISE after pushing an error message. The
 * error is raised here, once every C++ object of @p Impl is destroyed: lua_error does not
 * unwind C++ frames. C++ exceptions never cross into Lua.
 */
template <int (*Impl)(lua_State *), const char *Name>
int entry(lua_State *L) {
    int results = RAISE;
    try {
        results = Impl(L);
    } catch (const std::exception &e) {
        lua_pushfstring(L, "hl.plugin.vdm.%s: internal error: %s", Name, e.what());
    } catch (...) {
        lua_pushfstring(L, "hl.plugin.vdm.%s: internal error", Name);
    }
    if (results == RAISE)
        return lua_error(L);
    return results;
}

/** @brief "file:line:" of the Lua code calling the current C function. */
std::string callerLocation(lua_State *L) {
    luaL_where(L, 1);
    std::string where = lua_tostring(L, -1);
    lua_pop(L, 1);
    return where;
}

/** @brief Runtime functions cannot run while the configuration is parsed. */
bool inRuntimePhase(lua_State *L, std::string_view fn, int &results) {
    if (!CHyprlandUtils::get().isParsingConfig())
        return true;
    results = raise(L, fn,
                    "runtime function, it cannot be called while the configuration is "
                    "parsed (use it in keybinds or event handlers)");
    return false;
}

/** @brief Optional string field @p key of the table at @p index. */
Result<std::optional<std::string>> optionalString(lua_State *L, int index, const char *key) {
    lua_getfield(L, index, key);
    std::optional<std::string> value;
    if (lua_type(L, -1) == LUA_TSTRING)
        value = lua_tostring(L, -1);
    const bool ok = lua_isnil(L, -1) || value;
    lua_pop(L, 1);
    if (!ok)
        return fail(eErrorCode::BadArgument, std::format("option '{}' must be a string", key));
    return value;
}

/** @brief Fails when the table at @p index has keys outside @p allowed. */
Result<void> onlyKeys(lua_State *L, int index, std::initializer_list<std::string_view> allowed) {
    std::string unknown;
    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        lua_pop(L, 1);
        const bool known =
            lua_type(L, -1) == LUA_TSTRING &&
            std::ranges::find(allowed, std::string_view(lua_tostring(L, -1))) != allowed.end();
        if (!known && unknown.empty())
            unknown = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "(not a name)";
    }
    if (!unknown.empty())
        return fail(eErrorCode::BadArgument, std::format("unknown option '{}'", unknown));
    return {};
}

// ── configuration functions ─────────────────────────────────────────────────

/**
 * @brief Body of a configuration function: reads its table with @p read into @p slot.
 *
 * Configuration errors go to Hyprland's error overlay and do not stop the parse, as for
 * Hyprland's own functions. Calling it outside the parse is a Lua error.
 */
template <typename T, typename Reader>
int declare(lua_State *L, std::string_view fn, std::optional<T> &slot, Reader read) {
    auto &hypr = CHyprlandUtils::get();
    if (!hypr.isParsingConfig())
        return raise(L, fn, "configuration function, call it from the configuration file");

    const auto where = callerLocation(L);
    const auto report = [&](std::string_view message) {
        g_declarations.hasErrors = true;
        hypr.reportConfigError(std::format("{} hl.plugin.vdm.{}: {}", where, fn, message));
    };

    if (slot) {
        report("called more than once");
        return 0;
    }
    auto value = read(L, 1);
    if (!value) {
        for (const auto &error : value.error())
            report(error);
        return 0;
    }
    slot = std::move(*value);
    return 0;
}

constexpr char DESKTOPS[] = "desktops";

/** @brief hl.plugin.vdm.desktops(spec); also re-checks the lanes of outputs declared before. */
int desktopsImpl(lua_State *L) {
    const int results = declare(L, DESKTOPS, g_declarations.desktops, readDesktops);
    if (results == RAISE || !g_declarations.desktops)
        return results;
    const auto errors = validateLanes(g_declarations.outputs, *g_declarations.desktops);
    if (!errors.empty()) {
        const auto where = callerLocation(L);
        g_declarations.hasErrors = true;
        for (const auto &error : errors)
            CHyprlandUtils::get().reportConfigError(
                std::format("{} hl.plugin.vdm.{}: {}", where, DESKTOPS, error));
    }
    return results;
}

constexpr char DESKTOP[] = "desktop";

/** @brief hl.plugin.vdm.desktop(n, spec): the properties of one desktop (v0.9). */
int desktopImpl(lua_State *L) {
    auto &hypr = CHyprlandUtils::get();
    if (!hypr.isParsingConfig())
        return raise(L, DESKTOP, "configuration function, call it from the configuration file");
    const auto where = callerLocation(L);
    const int desktop = lua_isinteger(L, 1) ? static_cast<int>(lua_tointeger(L, 1)) : 0;
    const auto report = [&](std::string_view message) {
        g_declarations.hasErrors = true;
        hypr.reportConfigError(
            std::format("{} hl.plugin.vdm.{}({}): {}", where, DESKTOP, desktop, message));
    };
    if (!g_declarations.desktops) {
        report("call vdm.desktops first");
        return 0;
    }
    auto &config = *g_declarations.desktops;
    if (desktop < 1 || desktop > config.maxDesktops()) {
        report(std::format("the first argument must be a desktop number from 1 to {}",
                           config.maxDesktops()));
        return 0;
    }
    if (config.desktops.contains(desktop)) {
        report("called more than once for this desktop");
        return 0;
    }
    auto properties = readProperties(L, 2);
    if (!properties) {
        for (const auto &error : properties.error())
            report(error);
        return 0;
    }
    config.desktops[desktop] = std::move(*properties);
    return 0;
}

/**
 * @brief Body of vdm.output / vdm.profile: (name, spec), read, checked against the earlier
 *        declarations by @p check, then appended to @p list.
 */
template <typename T, typename Reader, typename Check>
int declareNamed(lua_State *L, std::string_view fn, std::vector<T> &list, Reader read,
                 Check check) {
    auto &hypr = CHyprlandUtils::get();
    if (!hypr.isParsingConfig())
        return raise(L, fn, "configuration function, call it from the configuration file");

    const auto where = callerLocation(L);
    std::string name = lua_type(L, 1) == LUA_TSTRING ? lua_tostring(L, 1) : "";
    const auto report = [&](std::string_view message) {
        g_declarations.hasErrors = true;
        hypr.reportConfigError(
            std::format("{} hl.plugin.vdm.{}(\"{}\"): {}", where, fn, name, message));
    };
    if (name.empty()) {
        report("the first argument must be a non-empty name");
        return 0;
    }
    auto value = read(L, 2);
    if (!value) {
        for (const auto &error : value.error())
            report(error);
        return 0;
    }
    value->name = name;
    const auto errors = check(*value);
    for (const auto &error : errors)
        report(error);
    if (errors.empty()) {
        list.push_back(std::move(*value));
        CVirtualDesktopManager::getInstance().onMonitorDeclarations();
    }
    return 0;
}

constexpr char OUTPUT[] = "output";

/** @brief hl.plugin.vdm.output(name, spec). */
int outputImpl(lua_State *L) {
    return declareNamed(L, OUTPUT, g_declarations.outputs, readOutput, [](const SOutputDecl &o) {
        return validateOutput(o, g_declarations.outputs,
                              g_declarations.desktops.value_or(SDesktopsConfig{}));
    });
}

constexpr char PROFILE[] = "profile";

/** @brief hl.plugin.vdm.profile(name, spec). */
int profileImpl(lua_State *L) {
    return declareNamed(
        L, PROFILE, g_declarations.profiles, readProfile, [](const SProfileDecl &p) {
            return validateProfile(p, g_declarations.outputs, g_declarations.profiles);
        });
}

constexpr char DEFAULTS[] = "defaults";

/** @brief hl.plugin.vdm.defaults(spec). */
int defaultsImpl(lua_State *L) {
    const int results = declare(L, DEFAULTS, g_declarations.defaults, readDefaults);
    if (results != RAISE)
        CVirtualDesktopManager::getInstance().onMonitorDeclarations();
    return results;
}

constexpr char APP_RULE[] = "app_rule";

/** @brief hl.plugin.vdm.app_rule(spec). */
int appRuleImpl(lua_State *L) {
    auto &hypr = CHyprlandUtils::get();
    if (!hypr.isParsingConfig())
        return raise(L, APP_RULE, "configuration function, call it from the configuration file");
    const auto where = callerLocation(L);
    auto rule = readAppRule(L, 1);
    const auto name = rule && !rule->name.empty()
                          ? rule->name
                          : std::format("rule {}", g_declarations.appRules.size() + 1);
    const auto report = [&](std::string_view message) {
        g_declarations.hasErrors = true;
        hypr.reportConfigError(
            std::format("{} hl.plugin.vdm.{}(\"{}\"): {}", where, APP_RULE, name, message));
    };
    if (!rule) {
        for (const auto &error : rule.error())
            report(error);
        return 0;
    }
    rule->name = name;
    auto errors = validateAppRule(*rule, g_declarations.appRules, g_declarations.outputs,
                                  g_declarations.desktops.value_or(SDesktopsConfig{}));
    for (const auto &[key, _] : rule->match)
        if (!hypr.isWindowMatchProperty(key))
            errors.push_back(std::format("field 'match': unknown property '{}'", key));
    for (const auto &error : errors)
        report(error);
    if (errors.empty())
        g_declarations.appRules.push_back(std::move(*rule));
    return 0;
}

constexpr char SCRATCHPAD[] = "scratchpad";

/** @brief hl.plugin.vdm.scratchpad(name, spec): a scratchpad every desktop has (v0.10). */
int scratchpadImpl(lua_State *L) {
    auto &hypr = CHyprlandUtils::get();
    if (!hypr.isParsingConfig())
        return raise(L, SCRATCHPAD, "configuration function, call it from the configuration file");
    const auto where = callerLocation(L);
    const std::string name = lua_type(L, 1) == LUA_TSTRING ? lua_tostring(L, 1) : "";
    const auto report = [&](std::string_view message) {
        g_declarations.hasErrors = true;
        hypr.reportConfigError(
            std::format("{} hl.plugin.vdm.{}(\"{}\"): {}", where, SCRATCHPAD, name, message));
    };
    if (const auto error = checkScratchpadName(name)) {
        report(lua_type(L, 1) == LUA_TSTRING ? *error : "the first argument must be a name");
        return 0;
    }
    if (std::ranges::any_of(g_declarations.scratchpads,
                            [&](const SScratchpadSpec &s) { return s.name == name; })) {
        report("declared more than once");
        return 0;
    }
    auto spec = readScratchpad(L, 2);
    if (!spec) {
        for (const auto &error : spec.error())
            report(error);
        return 0;
    }
    spec->name = name;
    g_declarations.scratchpads.push_back(std::move(*spec));
    return 0;
}

// ── runtime functions ───────────────────────────────────────────────────────

constexpr char SWITCH[] = "switch";

/** @brief hl.plugin.vdm.switch(target, opts): target is a number, "next", "prev" or "last". */
int switchImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, SWITCH, results))
        return results;

    SDesktopTarget target;
    if (lua_isinteger(L, 1)) {
        target = SDesktopTarget::desktop(static_cast<int>(lua_tointeger(L, 1)));
    } else if (lua_type(L, 1) == LUA_TSTRING && std::string_view(lua_tostring(L, 1)) == "next") {
        target = SDesktopTarget::next();
    } else if (lua_type(L, 1) == LUA_TSTRING && std::string_view(lua_tostring(L, 1)) == "prev") {
        target = SDesktopTarget::prev();
    } else if (lua_type(L, 1) == LUA_TSTRING && std::string_view(lua_tostring(L, 1)) == "last") {
        target = SDesktopTarget::last();
    } else {
        return raise(L, SWITCH,
                     "target must be a desktop number, \"next\", \"prev\" or \"last\"");
    }

    std::optional<std::string> group, output;
    if (!lua_isnoneornil(L, 2)) {
        if (!lua_istable(L, 2))
            return raise(L, SWITCH, "opts must be a table");
        if (auto ok = onlyKeys(L, 2, {"group", "output"}); !ok)
            return raise(L, SWITCH, ok.error().message);
        auto g = optionalString(L, 2, "group");
        auto o = optionalString(L, 2, "output");
        if (!g || !o)
            return raise(L, SWITCH, (!g ? g.error() : o.error()).message);
        group = *g;
        output = *o;
        if (group && output)
            return raise(L, SWITCH, "give either 'group' or 'output', not both");
    }

    const auto result =
        CVirtualDesktopManager::getInstance().submit(SSwitchCommand{target, group, output, true});
    if (!result)
        return raise(L, SWITCH, result.error().message);
    return 0;
}

constexpr char MOVE_WINDOW[] = "move_window";

/** @brief Optional number field @p key of the table at @p index. */
Result<std::optional<double>> optionalNumber(lua_State *L, int index, const char *key) {
    lua_getfield(L, index, key);
    std::optional<double> value;
    if (lua_type(L, -1) == LUA_TNUMBER)
        value = lua_tonumber(L, -1);
    const bool ok = lua_isnil(L, -1) || value;
    lua_pop(L, 1);
    if (!ok)
        return fail(eErrorCode::BadArgument, std::format("option '{}' must be a number", key));
    return value;
}

/** @brief hl.plugin.vdm.move_window(desktop, opts). */
int moveWindowImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, MOVE_WINDOW, results))
        return results;
    if (!lua_isinteger(L, 1))
        return raise(L, MOVE_WINDOW, "desktop must be a desktop number");

    SMoveRequest request;
    request.desktop = static_cast<int>(lua_tointeger(L, 1));
    if (!lua_isnoneornil(L, 2)) {
        if (!lua_istable(L, 2))
            return raise(L, MOVE_WINDOW, "opts must be a table");
        if (auto ok = onlyKeys(L, 2, {"window", "slot", "output", "x", "y", "follow"}); !ok)
            return raise(L, MOVE_WINDOW, ok.error().message);
        auto window = optionalString(L, 2, "window");
        auto output = optionalString(L, 2, "output");
        auto slot = optionalNumber(L, 2, "slot");
        auto x = optionalNumber(L, 2, "x");
        auto y = optionalNumber(L, 2, "y");
        for (const auto *error :
             {window ? nullptr : &window.error(), output ? nullptr : &output.error(),
              slot ? nullptr : &slot.error(), x ? nullptr : &x.error(), y ? nullptr : &y.error()})
            if (error)
                return raise(L, MOVE_WINDOW, error->message);
        lua_getfield(L, 2, "follow");
        const bool followOk = lua_isnil(L, -1) || lua_isboolean(L, -1);
        request.follow = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (!followOk)
            return raise(L, MOVE_WINDOW, "option 'follow' must be a boolean");
        if (*slot && (**slot != static_cast<int>(**slot)))
            return raise(L, MOVE_WINDOW, "option 'slot' must be an integer");
        if (*slot && *output)
            return raise(L, MOVE_WINDOW, "give either 'slot' or 'output', not both");
        if (x->has_value() != y->has_value())
            return raise(L, MOVE_WINDOW, "give 'x' and 'y' together");
        request.window = *window;
        request.output = *output;
        if (*slot)
            request.slot = static_cast<int>(**slot);
        request.x = *x;
        request.y = *y;
    }

    if (const auto result = CVirtualDesktopManager::getInstance().submit(SMoveCommand{request});
        !result)
        return raise(L, MOVE_WINDOW, result.error().message);
    return 0;
}

constexpr char FOCUS_WINDOW[] = "focus_window";

/** @brief hl.plugin.vdm.focus_window(address). */
int focusWindowImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, FOCUS_WINDOW, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING)
        return raise(L, FOCUS_WINDOW, "address must be a string");
    if (const auto result =
            CVirtualDesktopManager::getInstance().submit(SFocusCommand{lua_tostring(L, 1)});
        !result)
        return raise(L, FOCUS_WINDOW, result.error().message);
    return 0;
}

constexpr char RENAME[] = "rename";

/** @brief hl.plugin.vdm.rename(desktop, name). */
int renameImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, RENAME, results))
        return results;
    if (!lua_isinteger(L, 1) || lua_type(L, 2) != LUA_TSTRING)
        return raise(L, RENAME, "usage: rename(desktop, name)");
    const SRenameCommand command{static_cast<int>(lua_tointeger(L, 1)), lua_tostring(L, 2)};
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, RENAME, result.error().message);
    return 0;
}

constexpr char SET_PROPERTIES[] = "set_properties";

/** @brief hl.plugin.vdm.set_properties(desktop, spec): until the next reload (v0.9). */
int setPropertiesImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, SET_PROPERTIES, results))
        return results;
    if (!lua_isinteger(L, 1) || !lua_istable(L, 2))
        return raise(L, SET_PROPERTIES, "usage: set_properties(desktop, { field = value, … })");
    auto properties = readProperties(L, 2);
    if (!properties)
        return raise(L, SET_PROPERTIES, properties.error().front());
    if (properties->empty())
        return raise(L, SET_PROPERTIES, "give at least one property");
    SPropertiesCommand command;
    command.desktop = static_cast<int>(lua_tointeger(L, 1));
    command.set = std::move(*properties);
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, SET_PROPERTIES, result.error().message);
    return 0;
}

constexpr char RESET_PROPERTIES[] = "reset_properties";

/** @brief hl.plugin.vdm.reset_properties(desktop, fields?): every runtime field without. */
int resetPropertiesImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, RESET_PROPERTIES, results))
        return results;
    constexpr auto usage = "usage: reset_properties(desktop) or reset_properties(desktop, { \"layout\", … })";
    if (!lua_isinteger(L, 1) || !(lua_isnoneornil(L, 2) || lua_istable(L, 2)))
        return raise(L, RESET_PROPERTIES, usage);
    SPropertiesCommand command;
    command.desktop = static_cast<int>(lua_tointeger(L, 1));
    command.reset.emplace();
    if (lua_istable(L, 2)) {
        const auto n = lua_rawlen(L, 2);
        for (lua_Integer i = 1; i <= static_cast<lua_Integer>(n); ++i) {
            lua_rawgeti(L, 2, i);
            if (lua_type(L, -1) != LUA_TSTRING) {
                lua_pop(L, 1);
                return raise(L, RESET_PROPERTIES, usage);
            }
            command.reset->emplace_back(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, RESET_PROPERTIES, result.error().message);
    return 0;
}

constexpr char CREATE[] = "create";

/** @brief hl.plugin.vdm.create(name?): the new desktop's number (nil when queued). */
int createImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, CREATE, results))
        return results;
    SCreateCommand command;
    if (!lua_isnoneornil(L, 1)) {
        if (lua_type(L, 1) != LUA_TSTRING)
            return raise(L, CREATE, "usage: create() or create(name)");
        command.name = lua_tostring(L, 1);
    }
    auto &manager = CVirtualDesktopManager::getInstance();
    const auto result = manager.submit(command);
    if (!result)
        return raise(L, CREATE, result.error().message);
    if (*result)
        lua_pushnil(L);
    else
        lua_pushinteger(L, manager.getVirtualDesktopCount());
    return 1;
}

constexpr char DESTROY[] = "destroy";

/** @brief hl.plugin.vdm.destroy(desktop? | "current"). */
int destroyImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, DESTROY, results))
        return results;
    SDestroyCommand command;
    if (lua_isinteger(L, 1))
        command.desktop = static_cast<int>(lua_tointeger(L, 1));
    else if (!lua_isnoneornil(L, 1) &&
             !(lua_type(L, 1) == LUA_TSTRING && std::string_view(lua_tostring(L, 1)) == "current"))
        return raise(L, DESTROY, "usage: destroy(), destroy(desktop) or destroy(\"current\")");
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, DESTROY, result.error().message);
    return 0;
}

constexpr char USE_PROFILE[] = "use_profile";

/** @brief hl.plugin.vdm.use_profile(name | "auto"). */
int useProfileImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, USE_PROFILE, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING)
        return raise(L, USE_PROFILE, "usage: use_profile(name) or use_profile(\"auto\")");
    const SProfileCommand command{lua_tostring(L, 1)};
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, USE_PROFILE, result.error().message);
    return 0;
}

constexpr char LID[] = "lid";

/** @brief hl.plugin.vdm.lid("closed" | "open" | "auto"). */
int lidImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, LID, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING)
        return raise(L, LID, "usage: lid(\"closed\"), lid(\"open\") or lid(\"auto\")");
    const std::string_view state = lua_tostring(L, 1);
    if (state != "closed" && state != "open" && state != "auto")
        return raise(L, LID, "usage: lid(\"closed\"), lid(\"open\") or lid(\"auto\")");
    const SLidCommand command{std::string(state)};
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, LID, result.error().message);
    return 0;
}

constexpr char SESSION[] = "session";

/** @brief hl.plugin.vdm.session("save" | "forget"). */
int sessionImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, SESSION, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING)
        return raise(L, SESSION, "usage: session(\"save\") or session(\"forget\")");
    const std::string_view action = lua_tostring(L, 1);
    if (action != "save" && action != "forget")
        return raise(L, SESSION, "usage: session(\"save\") or session(\"forget\")");
    const SSessionCommand command{std::string(action)};
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, SESSION, result.error().message);
    return 0;
}

constexpr char LAYOUT[] = "layout";

/** @brief hl.plugin.vdm.layout("edit" | "cancel"). */
int layoutImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, LAYOUT, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING)
        return raise(L, LAYOUT, "usage: layout(\"edit\") or layout(\"cancel\")");
    const std::string_view action = lua_tostring(L, 1);
    if (action != "edit" && action != "cancel")
        return raise(L, LAYOUT, "usage: layout(\"edit\") or layout(\"cancel\")");
    const SLayoutCommand command{std::string(action)};
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, LAYOUT, result.error().message);
    return 0;
}

constexpr char TOGGLE_SCRATCHPAD[] = "toggle_scratchpad";
constexpr char MOVE_TO_SCRATCHPAD[] = "move_to_scratchpad";

/** @brief Body of toggle_scratchpad(name) and move_to_scratchpad(name, address?) (v0.10). */
int scratchpadRuntime(lua_State *L, const char *fn, std::string_view action) {
    int results = 0;
    if (!inRuntimePhase(L, fn, results))
        return results;
    const bool move = action == "move";
    if (lua_type(L, 1) != LUA_TSTRING || (move && !lua_isnoneornil(L, 2) && lua_type(L, 2) != LUA_TSTRING))
        return raise(L, fn, move ? "usage: move_to_scratchpad(name, address?)"
                                 : "usage: toggle_scratchpad(name)");
    SScratchpadCommand command{std::string(action), lua_tostring(L, 1), std::nullopt};
    if (move && lua_type(L, 2) == LUA_TSTRING)
        command.window = lua_tostring(L, 2);
    if (const auto error = checkScratchpadName(command.name))
        return raise(L, fn, *error);
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, fn, result.error().message);
    return 0;
}

/** @brief hl.plugin.vdm.toggle_scratchpad(name): summon or dismiss the current desktop's. */
int toggleScratchpadImpl(lua_State *L) {
    return scratchpadRuntime(L, TOGGLE_SCRATCHPAD, "toggle");
}

/** @brief hl.plugin.vdm.move_to_scratchpad(name, address?): a window in, or back out. */
int moveToScratchpadImpl(lua_State *L) {
    return scratchpadRuntime(L, MOVE_TO_SCRATCHPAD, "move");
}

constexpr char TOGGLE_STICKY[] = "toggle_sticky";

/** @brief hl.plugin.vdm.toggle_sticky(address?): the window on every desktop of its output, or
 *         not (v0.11). */
int toggleStickyImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, TOGGLE_STICKY, results))
        return results;
    if (!lua_isnoneornil(L, 1) && lua_type(L, 1) != LUA_TSTRING)
        return raise(L, TOGGLE_STICKY, "usage: toggle_sticky(address?)");
    SStickyCommand command{"toggle", std::nullopt};
    if (lua_type(L, 1) == LUA_TSTRING)
        command.window = lua_tostring(L, 1);
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, TOGGLE_STICKY, result.error().message);
    return 0;
}

constexpr char CAPTURE[] = "capture";

/** @brief hl.plugin.vdm.capture(name): the profile for the displays as they are, as text. */
int captureImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, CAPTURE, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING || lua_rawlen(L, 1) == 0)
        return raise(L, CAPTURE, "usage: capture(profile_name)");
    const auto text = CVirtualDesktopManager::getInstance().captureLayout(lua_tostring(L, 1)).text();
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

constexpr char SWAP_WINDOWS[] = "swap_windows";

/** @brief hl.plugin.vdm.swap_windows(a, b). */
int swapWindowsImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, SWAP_WINDOWS, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING || lua_type(L, 2) != LUA_TSTRING)
        return raise(L, SWAP_WINDOWS, "usage: swap_windows(address, address)");
    const SSwapCommand command{lua_tostring(L, 1), lua_tostring(L, 2)};
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, SWAP_WINDOWS, result.error().message);
    return 0;
}

constexpr char EXEC[] = "exec";

/** @brief hl.plugin.vdm.exec(command, opts). */
int execImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, EXEC, results))
        return results;
    if (lua_type(L, 1) != LUA_TSTRING)
        return raise(L, EXEC, "usage: exec(command, { desktop, slot | output | group, follow })");
    auto opts = readPlacement(L, 2);
    if (!opts)
        return raise(L, EXEC, opts.error().front());
    const SExecCommand command{lua_tostring(L, 1), opts->desktop, opts->target, opts->follow};
    if (command.command.empty())
        return raise(L, EXEC, "the command must not be empty");
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, EXEC, result.error().message);
    return 0;
}

constexpr char APPLY_RULES[] = "apply_rules";

/** @brief hl.plugin.vdm.apply_rules(address?). */
int applyRulesImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, APPLY_RULES, results))
        return results;
    SApplyRulesCommand command;
    if (!lua_isnoneornil(L, 1)) {
        if (lua_type(L, 1) != LUA_TSTRING)
            return raise(L, APPLY_RULES, "usage: apply_rules() or apply_rules(address)");
        command.window = lua_tostring(L, 1);
    }
    if (const auto result = CVirtualDesktopManager::getInstance().submit(command); !result)
        return raise(L, APPLY_RULES, result.error().message);
    return 0;
}

/** @brief Pushes @p value as a Lua value: objects and arrays become tables, null nil. */
void pushJson(lua_State *L, const nlohmann::json &value) {
    switch (value.type()) {
    case nlohmann::json::value_t::object:
        lua_createtable(L, 0, static_cast<int>(value.size()));
        for (const auto &[key, item] : value.items()) {
            pushJson(L, item);
            lua_setfield(L, -2, key.c_str());
        }
        break;
    case nlohmann::json::value_t::array: {
        lua_createtable(L, static_cast<int>(value.size()), 0);
        lua_Integer i = 1;
        for (const auto &item : value) {
            pushJson(L, item);
            lua_rawseti(L, -2, i++);
        }
        break;
    }
    case nlohmann::json::value_t::string:
        lua_pushstring(L, value.get_ref<const std::string &>().c_str());
        break;
    case nlohmann::json::value_t::boolean:
        lua_pushboolean(L, value.get<bool>());
        break;
    case nlohmann::json::value_t::number_integer:
    case nlohmann::json::value_t::number_unsigned:
        lua_pushinteger(L, value.get<lua_Integer>());
        break;
    case nlohmann::json::value_t::number_float:
        lua_pushnumber(L, value.get<double>());
        break;
    default:
        lua_pushnil(L);
        break;
    }
}

constexpr char WORKSPACE[] = "workspace";

/**
 * @brief hl.plugin.vdm.workspace(desktop, target): id of a desktop's workspace on a slot.
 *
 * Works in the configuration too (for window rules): there it uses what vdm.desktops()
 * declared earlier in the file, else the settings in effect.
 */
int workspaceImpl(lua_State *L) {
    if (!lua_isinteger(L, 1))
        return raise(L, WORKSPACE, "desktop must be a desktop number");
    const auto desktop = lua_tointeger(L, 1);
    const auto &config = CHyprlandUtils::get().isParsingConfig() && g_declarations.desktops
                             ? *g_declarations.desktops
                             : CVirtualDesktopManager::getInstance().getConfig();
    // Arithmetic: a desktop up to max, which may not exist yet (window rules).
    if (desktop < 1 || desktop > config.maxDesktops())
        return raise(L, WORKSPACE,
                     std::format("no desktop {} (at most {})", desktop, config.maxDesktops()));
    if (lua_type(L, 2) == LUA_TSTRING) {
        // An output with its own lane: its ids do not depend on the profile.
        const std::string name = lua_tostring(L, 2);
        const auto &decls = CHyprlandUtils::get().isParsingConfig()
                                ? g_declarations.outputs
                                : CVirtualDesktopManager::getInstance().getOutputDecls();
        const auto decl = std::ranges::find(decls, name, &SOutputDecl::name);
        if (decl == decls.end())
            return raise(L, WORKSPACE, std::format("no output named '{}'", name));
        if (decl->binding.value_or(config.binding) != eBinding::Output || !decl->lane)
            return raise(L, WORKSPACE,
                         std::format("output '{}' follows its slot, so its workspace ids depend on "
                                     "the profile; give a slot index, or declare it with binding "
                                     "= \"output\" and a lane",
                                     name));
        lua_pushinteger(L, Scheme::workspaceIdFor(static_cast<int>(desktop),
                                                  static_cast<size_t>(*decl->lane), config.stride));
        return 1;
    }
    if (!lua_isinteger(L, 2))
        return raise(L, WORKSPACE, "target must be a slot index");
    const auto slot = lua_tointeger(L, 2);
    if (slot < 0 || slot >= config.maxSlots)
        return raise(
            L, WORKSPACE,
            std::format("slot {} is outside 0..{} (max_slots)", slot, config.maxSlots - 1));
    lua_pushinteger(L, Scheme::workspaceIdFor(static_cast<int>(desktop), static_cast<size_t>(slot),
                                              config.stride));
    return 1;
}

constexpr char STATUS[] = "status";

/** @brief hl.plugin.vdm.status(): same content as vdstatus. */
int statusImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, STATUS, results))
        return results;
    pushJson(L, Queries::status());
    return 1;
}

constexpr char RULES[] = "rules";

/** @brief hl.plugin.vdm.rules(): same content as vdrules. */
int rulesImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, RULES, results))
        return results;
    pushJson(L, Queries::rules());
    return 1;
}

constexpr char WINDOWS[] = "windows";

/** @brief hl.plugin.vdm.windows(desktop?): same content as vdwindows. */
int windowsImpl(lua_State *L) {
    int results = 0;
    if (!inRuntimePhase(L, WINDOWS, results))
        return results;
    std::optional<int> desktop;
    if (!lua_isnoneornil(L, 1)) {
        if (!lua_isinteger(L, 1))
            return raise(L, WINDOWS, "desktop must be a desktop number");
        desktop = static_cast<int>(lua_tointeger(L, 1));
    }
    const auto result = Queries::windows(desktop);
    if (!result)
        return raise(L, WINDOWS, result.error().message);
    pushJson(L, *result);
    return 1;
}

} // namespace

void registerFunctions() {
    auto &hypr = CHyprlandUtils::get();
    if (!hypr.addLuaFunction(DESKTOPS, &entry<desktopsImpl, DESKTOPS>))
        AppLog::logError("failed to register hl.plugin.vdm.desktops");
    if (!hypr.addLuaFunction(DESKTOP, &entry<desktopImpl, DESKTOP>))
        AppLog::logError("failed to register hl.plugin.vdm.desktop");
    if (!hypr.addLuaFunction(DEFAULTS, &entry<defaultsImpl, DEFAULTS>))
        AppLog::logError("failed to register hl.plugin.vdm.defaults");
    if (!hypr.addLuaFunction(OUTPUT, &entry<outputImpl, OUTPUT>))
        AppLog::logError("failed to register hl.plugin.vdm.output");
    if (!hypr.addLuaFunction(PROFILE, &entry<profileImpl, PROFILE>))
        AppLog::logError("failed to register hl.plugin.vdm.profile");
    if (!hypr.addLuaFunction(SWITCH, &entry<switchImpl, SWITCH>))
        AppLog::logError("failed to register hl.plugin.vdm.switch");
    if (!hypr.addLuaFunction(MOVE_WINDOW, &entry<moveWindowImpl, MOVE_WINDOW>))
        AppLog::logError("failed to register hl.plugin.vdm.move_window");
    if (!hypr.addLuaFunction(FOCUS_WINDOW, &entry<focusWindowImpl, FOCUS_WINDOW>))
        AppLog::logError("failed to register hl.plugin.vdm.focus_window");
    if (!hypr.addLuaFunction(CREATE, &entry<createImpl, CREATE>))
        AppLog::logError("failed to register hl.plugin.vdm.create");
    if (!hypr.addLuaFunction(DESTROY, &entry<destroyImpl, DESTROY>))
        AppLog::logError("failed to register hl.plugin.vdm.destroy");
    if (!hypr.addLuaFunction(SET_PROPERTIES, &entry<setPropertiesImpl, SET_PROPERTIES>))
        AppLog::logError("failed to register hl.plugin.vdm.set_properties");
    if (!hypr.addLuaFunction(RESET_PROPERTIES, &entry<resetPropertiesImpl, RESET_PROPERTIES>))
        AppLog::logError("failed to register hl.plugin.vdm.reset_properties");
    if (!hypr.addLuaFunction(RENAME, &entry<renameImpl, RENAME>))
        AppLog::logError("failed to register hl.plugin.vdm.rename");
    if (!hypr.addLuaFunction(USE_PROFILE, &entry<useProfileImpl, USE_PROFILE>))
        AppLog::logError("failed to register hl.plugin.vdm.use_profile");
    if (!hypr.addLuaFunction(LID, &entry<lidImpl, LID>))
        AppLog::logError("failed to register hl.plugin.vdm.lid");
    if (!hypr.addLuaFunction(SESSION, &entry<sessionImpl, SESSION>))
        AppLog::logError("failed to register hl.plugin.vdm.session");
    if (!hypr.addLuaFunction(LAYOUT, &entry<layoutImpl, LAYOUT>))
        AppLog::logError("failed to register hl.plugin.vdm.layout");
    if (!hypr.addLuaFunction(TOGGLE_SCRATCHPAD, &entry<toggleScratchpadImpl, TOGGLE_SCRATCHPAD>))
        AppLog::logError("failed to register hl.plugin.vdm.toggle_scratchpad");
    if (!hypr.addLuaFunction(MOVE_TO_SCRATCHPAD, &entry<moveToScratchpadImpl, MOVE_TO_SCRATCHPAD>))
        AppLog::logError("failed to register hl.plugin.vdm.move_to_scratchpad");
    if (!hypr.addLuaFunction(TOGGLE_STICKY, &entry<toggleStickyImpl, TOGGLE_STICKY>))
        AppLog::logError("failed to register hl.plugin.vdm.toggle_sticky");
    if (!hypr.addLuaFunction(CAPTURE, &entry<captureImpl, CAPTURE>))
        AppLog::logError("failed to register hl.plugin.vdm.capture");
    if (!hypr.addLuaFunction(SWAP_WINDOWS, &entry<swapWindowsImpl, SWAP_WINDOWS>))
        AppLog::logError("failed to register hl.plugin.vdm.swap_windows");
    if (!hypr.addLuaFunction(WORKSPACE, &entry<workspaceImpl, WORKSPACE>))
        AppLog::logError("failed to register hl.plugin.vdm.workspace");
    if (!hypr.addLuaFunction(STATUS, &entry<statusImpl, STATUS>))
        AppLog::logError("failed to register hl.plugin.vdm.status");
    if (!hypr.addLuaFunction(SCRATCHPAD, &entry<scratchpadImpl, SCRATCHPAD>))
        AppLog::logError("failed to register hl.plugin.vdm.scratchpad");
    if (!hypr.addLuaFunction(APP_RULE, &entry<appRuleImpl, APP_RULE>))
        AppLog::logError("failed to register hl.plugin.vdm.app_rule");
    if (!hypr.addLuaFunction(EXEC, &entry<execImpl, EXEC>))
        AppLog::logError("failed to register hl.plugin.vdm.exec");
    if (!hypr.addLuaFunction(APPLY_RULES, &entry<applyRulesImpl, APPLY_RULES>))
        AppLog::logError("failed to register hl.plugin.vdm.apply_rules");
    if (!hypr.addLuaFunction(RULES, &entry<rulesImpl, RULES>))
        AppLog::logError("failed to register hl.plugin.vdm.rules");
    if (!hypr.addLuaFunction(WINDOWS, &entry<windowsImpl, WINDOWS>))
        AppLog::logError("failed to register hl.plugin.vdm.windows");
}

void resetDeclarations() {
    g_declarations = {};
}

const SDeclarations &declarations() {
    return g_declarations;
}

} // namespace VDM::Lua
