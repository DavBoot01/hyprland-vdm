#include "config/LuaReader.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <format>
#include <limits>
#include <optional>
#include <string_view>

namespace VDM::Lua {

namespace {

/** @brief Lua type name of the value at @p index, for error messages. */
std::string_view typeName(lua_State *L, int index) {
    return lua_typename(L, lua_type(L, index));
}

/** @brief Collects errors while reading one table. */
class CFieldReader {
public:
    explicit CFieldReader(lua_State *L)
        : m_L(L) {}

    void error(std::string_view field, std::string_view message) {
        m_errors.push_back(std::format("field '{}': {}", field, message));
    }

    std::optional<int> integer(std::string_view field, int index) {
        int isInteger = 0;
        const lua_Integer value = lua_tointegerx(m_L, index, &isInteger);
        if (!isInteger || value < std::numeric_limits<int>::min() ||
            value > std::numeric_limits<int>::max()) {
            error(field, std::format("expected an integer, got {}", describe(index)));
            return std::nullopt;
        }
        return static_cast<int>(value);
    }

    std::optional<bool> boolean(std::string_view field, int index) {
        if (!lua_isboolean(m_L, index)) {
            error(field, std::format("expected a boolean, got {}", describe(index)));
            return std::nullopt;
        }
        return lua_toboolean(m_L, index) != 0;
    }

    std::optional<std::string> string(std::string_view field, int index) {
        if (lua_type(m_L, index) != LUA_TSTRING) {
            error(field, std::format("expected a string, got {}", describe(index)));
            return std::nullopt;
        }
        size_t length = 0;
        const char *text = lua_tolstring(m_L, index, &length);
        return std::string(text, length);
    }

    std::optional<std::vector<std::string>> stringArray(std::string_view field, int index) {
        if (!lua_istable(m_L, index)) {
            error(field, std::format("expected an array of strings, got {}", describe(index)));
            return std::nullopt;
        }
        std::vector<std::string> out;
        const auto length = static_cast<lua_Integer>(lua_rawlen(m_L, index));
        bool ok = true;
        for (lua_Integer i = 1; i <= length; ++i) {
            lua_rawgeti(m_L, index, i);
            if (auto value = string(std::format("{}[{}]", field, i), -1))
                out.push_back(std::move(*value));
            else
                ok = false;
            lua_pop(m_L, 1);
        }
        if (!ok)
            return std::nullopt;
        return out;
    }

    /**
     * @brief Calls @p onField(name, valueIndex) for every string key of the table at
     *        @p index; non-string keys are errors.
     */
    template <typename F>
    void forEachField(std::string_view context, int index, F &&onField) {
        index = lua_absindex(m_L, index);
        lua_pushnil(m_L);
        while (lua_next(m_L, index) != 0) {
            if (lua_type(m_L, -2) == LUA_TSTRING)
                onField(std::string_view(lua_tostring(m_L, -2)), lua_gettop(m_L));
            else
                error(context, "keys must be field names");
            lua_pop(m_L, 1);
        }
    }

    std::vector<std::string> takeErrors() { return std::move(m_errors); }

private:
    lua_State *m_L;
    std::vector<std::string> m_errors;

    std::string describe(int index) {
        if (lua_type(m_L, index) == LUA_TNUMBER)
            return std::format("number {}", lua_tonumber(m_L, index));
        return std::string(typeName(m_L, index));
    }
};

void readSwipe(CFieldReader &reader, lua_State *L, int index, SDesktopsConfig &config) {
    if (lua_isboolean(L, index) && !lua_toboolean(L, index)) {
        config.swipe.reset();
        return;
    }
    if (!lua_istable(L, index)) {
        reader.error("swipe", std::format("expected a table or false, got {}", typeName(L, index)));
        return;
    }
    SSwipeConfig swipe;
    reader.forEachField("swipe", index, [&](std::string_view key, int value) {
        if (key == "fingers") {
            if (auto v = reader.integer("swipe.fingers", value))
                swipe.fingers = *v;
        } else if (key == "distance") {
            if (auto v = reader.integer("swipe.distance", value))
                swipe.distance = *v;
        } else if (key == "invert") {
            if (auto v = reader.boolean("swipe.invert", value))
                swipe.invert = *v;
        } else {
            reader.error(std::format("swipe.{}", key), "unknown field");
        }
    });
    config.swipe = swipe;
}

/** @brief An extra-output policy table (vdm.defaults{ extra = … }). */
void readExtra(CFieldReader &reader, lua_State *L, int index, SExtraPolicy &extra) {
    if (!lua_istable(L, index)) {
        reader.error("extra", std::format("expected a table, got {}", typeName(L, index)));
        return;
    }
    reader.forEachField("extra", index, [&](std::string_view key, int value) {
        const auto field = std::format("extra.{}", key);
        if (key == "action") {
            if (auto v = reader.string(field, value)) {
                if (*v != "extend" && *v != "mirror" && *v != "disable")
                    reader.error(field, "expected \"extend\", \"mirror\" or \"disable\"");
                extra.action = *v;
            }
        } else if (key == "placement") {
            if (auto v = reader.string(field, value)) {
                if (*v != "right" && *v != "left" && *v != "above" && *v != "below")
                    reader.error(field, "expected \"right\", \"left\", \"above\" or \"below\"");
                extra.placement = *v;
            }
        } else if (key == "mirror_of") {
            reader.error(field, "not allowed in vdm.defaults (a profile output is needed)");
        } else if (key == "mode") {
            if (auto v = reader.string(field, value))
                extra.mode = *v;
        } else if (key == "scale") {
            if (lua_type(L, value) == LUA_TSTRING &&
                std::string_view(lua_tostring(L, value)) == "auto")
                extra.scale.reset();
            else if (lua_type(L, value) == LUA_TNUMBER && lua_tonumber(L, value) > 0)
                extra.scale = lua_tonumber(L, value);
            else
                reader.error(field, "expected a positive number or \"auto\"");
        } else if (key == "group") {
            if (lua_isboolean(L, value) && !lua_toboolean(L, value))
                extra.group.reset();
            else if (auto v = reader.string(field, value))
                extra.group = *v;
        } else {
            reader.error(field, "unknown field");
        }
    });
    if (extra.action == "mirror")
        reader.error("extra.action", "\"mirror\" needs mirror_of, which only profiles have");
}

} // namespace

std::expected<SDefaultsConfig, std::vector<std::string>> readDefaults(lua_State *L, int index) {
    CFieldReader reader(L);
    SDefaultsConfig config;
    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (key == "extra") {
            readExtra(reader, L, value, config.extra);
        } else if (key == "debounce_ms") {
            if (auto v = reader.integer(key, value)) {
                if (*v < 0)
                    reader.error(key, "must not be negative");
                config.debounceMs = *v;
            }
        } else if (key == "notify") {
            if (auto v = reader.boolean(key, value))
                config.notify = *v;
        } else if (key == "notify_via") {
            if (auto v = reader.string(key, value)) {
                if (*v == "hyprland")
                    config.notifyVia = eNotifyVia::Hyprland;
                else if (*v == "events")
                    config.notifyVia = eNotifyVia::Events;
                else if (*v == "both")
                    config.notifyVia = eNotifyVia::Both;
                else
                    reader.error(
                        key, std::format(
                                 "expected \"hyprland\", \"events\" or \"both\", got \"{}\"", *v));
            }
        } else {
            reader.error(key, "unknown field");
        }
    });
    auto errors = reader.takeErrors();
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return config;
}

std::expected<SDesktopsConfig, std::vector<std::string>> readDesktops(lua_State *L, int index) {
    CFieldReader reader(L);
    SDesktopsConfig config;

    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }

    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (key == "count") {
            if (auto v = reader.integer(key, value))
                config.count = *v;
        } else if (key == "names") {
            if (auto v = reader.stringArray(key, value))
                config.names = std::move(*v);
        } else if (key == "stride") {
            if (auto v = reader.integer(key, value))
                config.stride = *v;
        } else if (key == "max_slots") {
            if (auto v = reader.integer(key, value))
                config.maxSlots = *v;
        } else if (key == "binding") {
            if (auto v = reader.string(key, value)) {
                if (*v == "slot")
                    config.binding = eBinding::Slot;
                else if (*v == "output")
                    config.binding = eBinding::Output;
                else
                    reader.error(key,
                                 std::format("expected \"slot\" or \"output\", got \"{}\"", *v));
            }
        } else if (key == "wrap") {
            if (auto v = reader.boolean(key, value))
                config.wrap = *v;
        } else if (key == "sync_external") {
            if (auto v = reader.boolean(key, value))
                config.syncExternal = *v;
        } else if (key == "name_template") {
            if (auto v = reader.string(key, value))
                config.nameTemplate = std::move(*v);
        } else if (key == "swipe") {
            readSwipe(reader, L, value, config);
        } else if (key == "notify") {
            if (auto v = reader.boolean(key, value))
                config.notify = *v;
        } else {
            reader.error(key, "unknown field");
        }
    });

    auto errors = reader.takeErrors();
    if (errors.empty())
        errors = validate(config);
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return config;
}

} // namespace VDM::Lua
