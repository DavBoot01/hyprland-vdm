#include "config/LuaReader.hpp"

#include "core/MonitorConfig.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <algorithm>
#include <cstdlib>
#include <format>
#include <limits>
#include <map>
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

/** @brief Gaps: a non-negative integer, or a string of one to four ("5 10"). */
std::optional<SGaps> readGaps(CFieldReader &reader, lua_State *L, std::string_view field, int index) {
    if (lua_type(L, index) == LUA_TSTRING) {
        auto gaps = parseGaps(lua_tostring(L, index));
        if (!gaps) {
            reader.error(field, gaps.error());
            return std::nullopt;
        }
        return *gaps;
    }
    const auto value = reader.integer(field, index);
    if (!value)
        return std::nullopt;
    if (*value < 0) {
        reader.error(field, "must not be negative");
        return std::nullopt;
    }
    return SGaps{*value, *value, *value, *value};
}

/** @brief layout_opts: names to strings, booleans or numbers, kept as strings. */
std::optional<std::map<std::string, std::string>> readLayoutOpts(CFieldReader &reader,
                                                                 lua_State *L, int index) {
    if (!lua_istable(L, index)) {
        reader.error("layout_opts", std::format("expected a table, got {}", typeName(L, index)));
        return std::nullopt;
    }
    std::map<std::string, std::string> opts;
    bool ok = true;
    reader.forEachField("layout_opts", index, [&](std::string_view key, int value) {
        const auto field = std::format("layout_opts.{}", key);
        switch (lua_type(L, value)) {
        case LUA_TSTRING:
            opts[std::string(key)] = lua_tostring(L, value);
            break;
        case LUA_TBOOLEAN:
            opts[std::string(key)] = lua_toboolean(L, value) ? "true" : "false";
            break;
        case LUA_TNUMBER:
            opts[std::string(key)] = lua_isinteger(L, value)
                                         ? std::to_string(lua_tointeger(L, value))
                                         : std::format("{}", lua_tonumber(L, value));
            break;
        default:
            reader.error(field, std::format("expected a string, boolean or number, got {}",
                                            typeName(L, value)));
            ok = false;
        }
    });
    if (!ok)
        return std::nullopt;
    return opts;
}

/**
 * @brief Reads @p key into @p properties when it is a property field (v0.9).
 * @return false when @p key is not one.
 */
bool readPropertyField(CFieldReader &reader, lua_State *L, std::string_view key, int value,
                       SDesktopProperties &properties) {
    if (key == "layout") {
        if (auto v = reader.string(key, value))
            properties.layout = std::move(*v);
    } else if (key == "layout_opts") {
        if (auto v = readLayoutOpts(reader, L, value))
            properties.layoutOpts = std::move(*v);
    } else if (key == "gaps_in") {
        if (auto v = readGaps(reader, L, key, value))
            properties.gapsIn = *v;
    } else if (key == "gaps_out") {
        if (auto v = readGaps(reader, L, key, value))
            properties.gapsOut = *v;
    } else if (key == "border_size") {
        if (auto v = reader.integer(key, value))
            properties.borderSize = *v;
    } else if (key == "no_rounding") {
        if (auto v = reader.boolean(key, value))
            properties.noRounding = *v;
    } else if (key == "no_shadow") {
        if (auto v = reader.boolean(key, value))
            properties.noShadow = *v;
    } else if (key == "decorate") {
        if (auto v = reader.boolean(key, value))
            properties.decorate = *v;
    } else if (key == "wallpaper") {
        if (auto v = reader.string(key, value)) {
            const char *home = std::getenv("HOME");
            properties.wallpaper = expandHome(*v, home ? home : "");
        }
    } else {
        return false;
    }
    return true;
}

/** @brief vdm.desktops{ dynamic = { spare, shrink_delay_ms } | false }. */
void readDynamic(CFieldReader &reader, lua_State *L, int index, SDesktopsConfig &config) {
    if (lua_isboolean(L, index) && !lua_toboolean(L, index)) {
        config.dynamic.reset();
        return;
    }
    if (!lua_istable(L, index)) {
        reader.error("dynamic",
                     std::format("expected a table or false, got {}", typeName(L, index)));
        return;
    }
    SDynamicConfig dynamic;
    reader.forEachField("dynamic", index, [&](std::string_view key, int value) {
        if (key == "spare") {
            if (auto v = reader.integer("dynamic.spare", value))
                dynamic.spare = *v;
        } else if (key == "shrink_delay_ms") {
            if (auto v = reader.integer("dynamic.shrink_delay_ms", value))
                dynamic.shrinkDelayMs = *v;
        } else {
            reader.error(std::format("dynamic.{}", key), "unknown field");
        }
    });
    config.dynamic = dynamic;
}

/** @brief An extra-output policy table (vdm.defaults{ extra = … }). */
void readExtra(CFieldReader &reader, lua_State *L, int index, SExtraPolicy &extra, bool inProfile) {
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
            if (!inProfile)
                reader.error(field, "not allowed in vdm.defaults (a profile output is needed)");
            else if (auto v = reader.string(field, value))
                extra.mirrorOf = *v;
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
    if (extra.action == "mirror" && !inProfile)
        reader.error("extra.action", "\"mirror\" needs mirror_of, which only profiles have");
}

/** @brief A scale: a positive number or "auto" (0). */
std::optional<double> readScale(CFieldReader &reader, lua_State *L, std::string_view field,
                                int value) {
    if (lua_type(L, value) == LUA_TSTRING && std::string_view(lua_tostring(L, value)) == "auto")
        return 0.0;
    if (lua_type(L, value) == LUA_TNUMBER && lua_tonumber(L, value) > 0)
        return lua_tonumber(L, value);
    reader.error(field, "expected a positive number or \"auto\"");
    return std::nullopt;
}

} // namespace

std::expected<SOutputDecl, std::vector<std::string>> readOutput(lua_State *L, int index) {
    CFieldReader reader(L);
    SOutputDecl output;
    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (key == "make" || key == "model" || key == "serial" || key == "connector") {
            if (auto v = reader.string(key, value)) {
                // EDID fields are compared after trimming surrounding spaces.
                auto trimmed = *v;
                trimmed.erase(0, trimmed.find_first_not_of(" \t"));
                trimmed.erase(trimmed.find_last_not_of(" \t") + 1);
                (key == "make"     ? output.make
                 : key == "model"  ? output.model
                 : key == "serial" ? output.serial
                                   : output.connector) = trimmed;
            }
        } else if (key == "mode") {
            if (auto v = reader.string(key, value))
                output.mode = *v;
        } else if (key == "scale") {
            if (auto v = readScale(reader, L, key, value))
                output.scale = *v;
        } else if (key == "transform") {
            if (auto v = reader.integer(key, value))
                output.transform = *v;
        } else if (key == "vrr") {
            if (auto v = reader.integer(key, value))
                output.vrr = *v;
        } else if (key == "binding") {
            if (auto v = reader.string(key, value)) {
                if (*v == "slot")
                    output.binding = eBinding::Slot;
                else if (*v == "output")
                    output.binding = eBinding::Output;
                else
                    reader.error(key, "expected \"slot\" or \"output\"");
            }
        } else if (key == "lane") {
            if (auto v = reader.integer(key, value)) {
                if (*v < 0)
                    reader.error(key, "must not be negative");
                output.lane = *v;
            }
        } else if (key == "lid") {
            if (auto v = reader.boolean(key, value))
                output.lid = *v;
        } else {
            reader.error(key, "unknown field");
        }
    });
    auto errors = reader.takeErrors();
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return output;
}

std::expected<SProfileDecl, std::vector<std::string>> readProfile(lua_State *L, int index) {
    CFieldReader reader(L);
    SProfileDecl profile;
    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    index = lua_absindex(L, index);
    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (key == "extra") {
            SExtraPolicy extra;
            readExtra(reader, L, value, extra, /*inProfile=*/true);
            profile.extra = extra;
        } else if (key == "outputs") {
            if (!lua_istable(L, value)) {
                reader.error(key, "expected an array of entries");
                return;
            }
            const auto length = static_cast<lua_Integer>(lua_rawlen(L, value));
            for (lua_Integer i = 1; i <= length; ++i) {
                lua_rawgeti(L, value, i);
                const int entryIndex = lua_gettop(L);
                const auto prefix = std::format("outputs[{}]", i);
                SProfileEntry entry;
                bool hasOutput = false;
                if (!lua_istable(L, entryIndex)) {
                    reader.error(prefix, "expected a table");
                } else {
                    reader.forEachField(prefix, entryIndex, [&](std::string_view k, int v) {
                        const auto field = std::format("{}.{}", prefix, k);
                        if (k == "output") {
                            if (auto s = reader.string(field, v)) {
                                entry.output = *s;
                                hasOutput = true;
                            }
                        } else if (k == "position") {
                            if (auto s = reader.string(field, v)) {
                                if (*s != "auto") {
                                    entry.position = parsePosition(*s);
                                    if (!entry.position)
                                        reader.error(field, "expected \"XxY\" or \"auto\"");
                                }
                            }
                        } else if (k == "disabled") {
                            if (auto b = reader.boolean(field, v))
                                entry.disabled = *b;
                        } else if (k == "mode") {
                            if (auto s = reader.string(field, v))
                                entry.mode = *s;
                        } else if (k == "scale") {
                            entry.scale = readScale(reader, L, field, v);
                        } else if (k == "transform") {
                            if (auto n = reader.integer(field, v))
                                entry.transform = *n;
                        } else if (k == "vrr") {
                            if (auto n = reader.integer(field, v))
                                entry.vrr = *n;
                        } else if (k == "mirror_of") {
                            if (auto s = reader.string(field, v))
                                entry.mirrorOf = *s;
                        } else if (k == "group") {
                            if (auto s = reader.string(field, v)) {
                                if (s->empty())
                                    reader.error(field, "must not be empty");
                                entry.group = *s;
                            }
                        } else if (k == "static") {
                            if (auto b = reader.boolean(field, v))
                                entry.isStatic = *b;
                        } else {
                            reader.error(field, "unknown field");
                        }
                    });
                    if (!hasOutput)
                        reader.error(prefix, "missing field 'output'");
                }
                lua_pop(L, 1);
                profile.outputs.push_back(std::move(entry));
            }
        } else {
            reader.error(key, "unknown field");
        }
    });
    auto errors = reader.takeErrors();
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return profile;
}

std::expected<SDefaultsConfig, std::vector<std::string>> readDefaults(lua_State *L, int index) {
    CFieldReader reader(L);
    SDefaultsConfig config;
    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (key == "extra") {
            readExtra(reader, L, value, config.extra, /*inProfile=*/false);
        } else if (key == "debounce_ms") {
            if (auto v = reader.integer(key, value)) {
                if (*v < 0)
                    reader.error(key, "must not be negative");
                config.debounceMs = *v;
            }
        } else if (key == "notify") {
            if (auto v = reader.boolean(key, value))
                config.notify = *v;
        } else if (key == "restore") {
            if (auto v = reader.boolean(key, value))
                config.restore = *v;
        } else if (key == "persist") {
            if (auto v = reader.boolean(key, value))
                config.persist = *v;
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
            if (auto v = reader.integer(key, value)) {
                config.count = *v;
                config.countGiven = true;
            }
        } else if (key == "min") {
            if (auto v = reader.integer(key, value))
                config.min = *v;
        } else if (key == "max") {
            if (auto v = reader.integer(key, value))
                config.max = *v;
        } else if (key == "dynamic") {
            readDynamic(reader, L, value, config);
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
        } else if (key == "back_and_forth") {
            if (auto v = reader.boolean(key, value))
                config.backAndForth = *v;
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
        } else if (!readPropertyField(reader, L, key, value, config.properties)) {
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

namespace {

/** @brief Match value as Hyprland's hl.window_rule takes it: string, boolean or integer. */
std::optional<std::string> matchValue(CFieldReader &reader, lua_State *L, std::string_view key,
                                      int index) {
    switch (lua_type(L, index)) {
    case LUA_TSTRING:
        return std::string(lua_tostring(L, index));
    case LUA_TBOOLEAN:
        return lua_toboolean(L, index) ? "true" : "false";
    case LUA_TNUMBER:
        if (auto v = reader.integer(std::format("match.{}", key), index))
            return std::to_string(*v);
        return std::nullopt;
    default:
        reader.error(std::format("match.{}", key),
                     std::format("expected a string, boolean or integer, got {}",
                                 typeName(L, index)));
        return std::nullopt;
    }
}

/** @brief Reads a target field (slot, output, group); false if @p key is not one. */
bool readTargetField(CFieldReader &reader, std::string_view key, int value, SAppTarget &target,
                     int &targets) {
    if (key == "slot") {
        if (auto v = reader.integer(key, value))
            target = {SAppTarget::eKind::Slot, *v, ""};
    } else if (key == "output" || key == "group") {
        if (auto v = reader.string(key, value))
            target = {key == "output" ? SAppTarget::eKind::Output : SAppTarget::eKind::Group, 0,
                      std::move(*v)};
    } else {
        return false;
    }
    ++targets;
    return true;
}

} // namespace

std::expected<SAppRule, std::vector<std::string>> readAppRule(lua_State *L, int index) {
    CFieldReader reader(L);
    SAppRule rule;
    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    bool hasDesktop = false, hasMatch = false, hasFollow = false;
    int targets = 0;
    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (key == "name") {
            if (auto v = reader.string(key, value))
                rule.name = std::move(*v);
        } else if (key == "desktop") {
            hasDesktop = true;
            if (auto v = reader.integer(key, value))
                rule.desktop = *v;
        } else if (key == "follow") {
            hasFollow = true;
            if (auto v = reader.boolean(key, value))
                rule.follow = *v;
        } else if (key == "sticky") {
            if (auto v = reader.boolean(key, value))
                rule.sticky = *v;
        } else if (key == "match") {
            hasMatch = true;
            if (!lua_istable(L, value)) {
                reader.error(key, std::format("expected a table, got {}", typeName(L, value)));
                return;
            }
            reader.forEachField("match", value, [&](std::string_view prop, int v) {
                if (auto text = matchValue(reader, L, prop, v))
                    rule.match.emplace_back(std::string(prop), std::move(*text));
            });
        } else if (!readTargetField(reader, key, value, rule.target, targets)) {
            reader.error(key, "unknown field");
        }
    });
    if (!hasMatch)
        reader.error("match", "required");
    if (rule.sticky) {
        // A sticky window follows the output it opens on: nothing else to place.
        if (hasDesktop)
            reader.error("desktop", "not with sticky (the window follows its output)");
        if (hasFollow)
            reader.error("follow", "not with sticky");
        if (targets > 0)
            reader.error(rule.target.kind == SAppTarget::eKind::Slot ? "slot"
                         : rule.target.kind == SAppTarget::eKind::Output ? "output"
                                                                         : "group",
                         "not with sticky (use hl.window_rule with monitor for the output)");
    } else if (!hasDesktop) {
        reader.error("desktop", "required");
    }
    if (targets > 1)
        reader.error("slot", "give at most one of slot, output and group");
    // Lua tables have no order: sort for a stable rule.
    std::ranges::sort(rule.match);
    auto errors = reader.takeErrors();
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return rule;
}

std::expected<SPlacementSpec, std::vector<std::string>> readPlacement(lua_State *L, int index) {
    CFieldReader reader(L);
    SPlacementSpec spec;
    if (lua_isnoneornil(L, index))
        return spec;
    if (!lua_istable(L, index)) {
        reader.error("opts", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    int targets = 0;
    reader.forEachField("opts", index, [&](std::string_view key, int value) {
        if (key == "desktop") {
            if (auto v = reader.integer(key, value))
                spec.desktop = *v;
        } else if (key == "follow") {
            if (auto v = reader.boolean(key, value))
                spec.follow = *v;
        } else if (!readTargetField(reader, key, value, spec.target, targets)) {
            reader.error(key, "unknown field");
        }
    });
    if (targets > 1)
        reader.error("slot", "give at most one of slot, output and group");
    auto errors = reader.takeErrors();
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return spec;
}

std::expected<SScratchpadSpec, std::vector<std::string>> readScratchpad(lua_State *L, int index) {
    CFieldReader reader(L);
    SScratchpadSpec spec;
    if (lua_isnoneornil(L, index))
        return spec;
    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (key == "exec") {
            if (auto v = reader.string(key, value)) {
                if (v->find_first_not_of(" \t") == std::string::npos)
                    reader.error(key, "must not be empty");
                else
                    spec.exec = std::move(*v);
            }
        } else {
            reader.error(key, "unknown field");
        }
    });
    auto errors = reader.takeErrors();
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return spec;
}

std::expected<SDesktopProperties, std::vector<std::string>> readProperties(lua_State *L, int index) {
    CFieldReader reader(L);
    SDesktopProperties properties;
    if (!lua_istable(L, index)) {
        reader.error("spec", std::format("expected a table, got {}", typeName(L, index)));
        return std::unexpected(reader.takeErrors());
    }
    reader.forEachField("spec", index, [&](std::string_view key, int value) {
        if (!readPropertyField(reader, L, key, value, properties))
            reader.error(key, "unknown field");
    });
    auto errors = reader.takeErrors();
    if (errors.empty())
        errors = validate(properties);
    if (!errors.empty())
        return std::unexpected(std::move(errors));
    return properties;
}

} // namespace VDM::Lua
