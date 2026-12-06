#include "config/LuaReader.hpp"

#include <gtest/gtest.h>

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

#include <memory>
#include <string>

using namespace VDM;

namespace {

/** @brief Evaluates `return <table>` and reads it as vdm.desktops() would. */
std::expected<SDesktopsConfig, std::vector<std::string>> read(const std::string &table) {
    std::unique_ptr<lua_State, decltype(&lua_close)> L(luaL_newstate(), &lua_close);
    luaL_openlibs(L.get());
    const std::string code = "return " + table;
    if (luaL_dostring(L.get(), code.c_str()) != LUA_OK)
        ADD_FAILURE() << lua_tostring(L.get(), -1);
    const int top = lua_gettop(L.get());
    auto result = Lua::readDesktops(L.get(), -1);
    EXPECT_EQ(lua_gettop(L.get()), top) << "stack not balanced";
    return result;
}

bool mentions(const std::vector<std::string> &errors, const std::string &text) {
    for (const auto &e : errors)
        if (e.find(text) != std::string::npos)
            return true;
    return false;
}

} // namespace

TEST(LuaReader, EmptyTableGivesDefaults) {
    const auto config = read("{}");
    ASSERT_TRUE(config);
    EXPECT_EQ(*config, SDesktopsConfig{});
}

TEST(LuaReader, ReadsEveryField) {
    const auto config = read(R"({
        count = 3, names = { "Main", "Web" }, stride = 50, max_slots = 2, binding = "output",
        wrap = false, sync_external = false, name_template = "{index}", notify = true,
        back_and_forth = true, swipe = { fingers = 4, distance = 200, invert = true } })");
    ASSERT_TRUE(config) << config.error().front();
    EXPECT_EQ(config->count, 3);
    EXPECT_EQ(config->names, (std::vector<std::string>{"Main", "Web"}));
    EXPECT_EQ(config->stride, 50);
    EXPECT_EQ(config->maxSlots, 2);
    EXPECT_EQ(config->binding, eBinding::Output);
    EXPECT_FALSE(config->wrap);
    EXPECT_TRUE(config->backAndForth);
    EXPECT_FALSE(config->syncExternal);
    EXPECT_EQ(config->nameTemplate, "{index}");
    EXPECT_TRUE(config->notify);
    ASSERT_TRUE(config->swipe);
    EXPECT_EQ(*config->swipe, (SSwipeConfig{4, 200, true}));
}

TEST(LuaReader, SwipeFalseDisablesIt) {
    const auto config = read("{ swipe = false }");
    ASSERT_TRUE(config);
    EXPECT_FALSE(config->swipe);
}

TEST(LuaReader, IntegralFloatIsAnInteger) {
    const auto config = read("{ count = 4.0 }");
    ASSERT_TRUE(config);
    EXPECT_EQ(config->count, 4);
}

TEST(LuaReader, WrongTypesNameTheField) {
    const auto config = read(R"({ count = "five", wrap = 1, names = { "a", 2 } })");
    ASSERT_FALSE(config);
    EXPECT_TRUE(mentions(config.error(), "field 'count': expected an integer, got string"));
    EXPECT_TRUE(mentions(config.error(), "field 'wrap': expected a boolean"));
    EXPECT_TRUE(mentions(config.error(), "field 'names[2]': expected a string"));
}

TEST(LuaReader, UnknownFieldsAreErrors) {
    const auto config = read("{ cuont = 3, swipe = { finger = 3 } }");
    ASSERT_FALSE(config);
    EXPECT_TRUE(mentions(config.error(), "field 'cuont': unknown field"));
    EXPECT_TRUE(mentions(config.error(), "field 'swipe.finger': unknown field"));
}

TEST(LuaReader, NotATable) {
    const auto config = read("5");
    ASSERT_FALSE(config);
    EXPECT_TRUE(mentions(config.error(), "expected a table, got number"));
}

TEST(LuaReader, BindingMustBeKnown) {
    const auto config = read(R"({ binding = "monitor" })");
    ASSERT_FALSE(config);
    EXPECT_TRUE(mentions(config.error(), "field 'binding'"));
}

TEST(DesktopsConfig, StrideMustExceedCount) {
    SDesktopsConfig config;
    config.count = 10;
    config.stride = 10;
    EXPECT_TRUE(mentions(validate(config), "field 'stride'"));
    config.stride = 11;
    EXPECT_TRUE(validate(config).empty());
}

TEST(DesktopsConfig, IdsMustFitIn32Bits) {
    SDesktopsConfig config;
    config.stride = 1'000'000'000;
    config.maxSlots = 3; // 2'000'000'005 fits
    EXPECT_TRUE(validate(config).empty());
    config.maxSlots = 4; // 3'000'000'005 does not
    EXPECT_TRUE(mentions(validate(config), "field 'max_slots'"));
}

TEST(DesktopsConfig, NamesMustBeUniqueAndNotEmpty) {
    SDesktopsConfig config;
    config.names = {"Main", "", "Main"};
    const auto errors = validate(config);
    EXPECT_TRUE(mentions(errors, "entry 2 is empty"));
    EXPECT_TRUE(mentions(errors, "'Main' is used more than once"));
}

TEST(DesktopsConfig, NamesBeyondCountAreIgnored) {
    SDesktopsConfig config;
    config.count = 2;
    config.names = {"A", "B", "A"};
    EXPECT_TRUE(validate(config).empty());
}

TEST(DesktopsConfig, CountAndSlotsAtLeastOne) {
    SDesktopsConfig config;
    config.count = 0;
    config.maxSlots = 0;
    const auto errors = validate(config);
    EXPECT_TRUE(mentions(errors, "field 'count'"));
    EXPECT_TRUE(mentions(errors, "field 'max_slots'"));
}

namespace {

std::expected<SDefaultsConfig, std::vector<std::string>> readDefaults(const std::string &table) {
    std::unique_ptr<lua_State, decltype(&lua_close)> L(luaL_newstate(), &lua_close);
    luaL_openlibs(L.get());
    const std::string code = "return " + table;
    if (luaL_dostring(L.get(), code.c_str()) != LUA_OK)
        ADD_FAILURE() << lua_tostring(L.get(), -1);
    return Lua::readDefaults(L.get(), -1);
}

} // namespace

TEST(LuaReaderDefaults, EmptyTableGivesDefaults) {
    const auto config = readDefaults("{}");
    ASSERT_TRUE(config);
    EXPECT_EQ(*config, SDefaultsConfig{});
    EXPECT_EQ(config->notifyVia, eNotifyVia::Hyprland);
    EXPECT_TRUE(config->restore);
    EXPECT_TRUE(config->persist);
}

TEST(LuaReaderDefaults, ReadsEveryField) {
    const auto config = readDefaults(R"({ notify_via = "both", notify = false, debounce_ms = 800,
        restore = false, persist = false, extra = { action = "disable", placement = "left", mode = "1920x1080", scale = 1.5, group = false } })");
    ASSERT_TRUE(config) << config.error().front();
    EXPECT_EQ(config->notifyVia, eNotifyVia::Both);
    EXPECT_FALSE(config->notify);
    EXPECT_EQ(config->debounceMs, 800);
    EXPECT_FALSE(config->restore);
    EXPECT_FALSE(config->persist);
    EXPECT_EQ(config->extra.action, "disable");
    EXPECT_EQ(config->extra.placement, "left");
    EXPECT_EQ(config->extra.scale, 1.5);
    EXPECT_FALSE(config->extra.group);
}

TEST(LuaReaderDefaults, Errors) {
    const auto config = readDefaults(R"({ notify_via = "mail", debounce_ms = -1, restore = "yes", persist = 0,
        extra = { action = "mirror", mirror_of = "x", scale = 0, side = 1 } })");
    ASSERT_FALSE(config);
    EXPECT_TRUE(mentions(config.error(), "field 'notify_via'"));
    EXPECT_TRUE(mentions(config.error(), "field 'debounce_ms': must not be negative"));
    EXPECT_TRUE(mentions(config.error(), "field 'restore'"));
    EXPECT_TRUE(mentions(config.error(), "field 'persist'"));
    EXPECT_TRUE(mentions(config.error(), "field 'extra.mirror_of': not allowed"));
    EXPECT_TRUE(mentions(config.error(), "field 'extra.scale'"));
    EXPECT_TRUE(mentions(config.error(), "field 'extra.side': unknown field"));
    EXPECT_TRUE(mentions(config.error(), "field 'extra.action'"));
}

TEST(LuaReader, ReadsAVariableNumberOfDesktops) {
    const auto config = read("{ min = 2, max = 9, dynamic = { spare = 2, shrink_delay_ms = 0 } }");
    ASSERT_TRUE(config) << config.error().front();
    EXPECT_TRUE(config->variable());
    EXPECT_EQ(config->minDesktops(), 2);
    EXPECT_EQ(config->maxDesktops(), 9);
    ASSERT_TRUE(config->dynamic);
    EXPECT_EQ(config->dynamic->spare, 2);
    EXPECT_EQ(config->dynamic->shrinkDelayMs, 0);

    const auto range = read("{ min = 3 }");
    ASSERT_TRUE(range);
    EXPECT_FALSE(range->dynamic);
    EXPECT_EQ(range->maxDesktops(), 99) << "max defaults to stride - 1";

    const auto fixed = read("{ count = 4 }");
    ASSERT_TRUE(fixed);
    EXPECT_FALSE(fixed->variable());
    EXPECT_EQ(fixed->minDesktops(), 4);
    EXPECT_EQ(fixed->maxDesktops(), 4);
}

TEST(LuaReader, ChecksAVariableNumberOfDesktops) {
    const auto mentionsIn = [](const std::string &table, const std::string &text) {
        const auto config = read(table);
        return !config && mentions(config.error(), text);
    };
    EXPECT_TRUE(mentionsIn("{ count = 4, min = 2 }", "field 'count': cannot be combined"));
    EXPECT_TRUE(mentionsIn("{ dynamic = { spare = 1 } }", "field 'max': required with dynamic"));
    EXPECT_TRUE(
        mentionsIn("{ min = 4, max = 4, dynamic = {} }", "field 'dynamic': needs min < max"));
    EXPECT_TRUE(mentionsIn("{ min = 5, max = 3 }", "field 'min': must not be greater than max"));
    EXPECT_TRUE(mentionsIn("{ min = 0 }", "field 'min': must be at least 1"));
    EXPECT_TRUE(mentionsIn("{ max = 100 }", "field 'max': must be less than stride"));
    EXPECT_TRUE(mentionsIn("{ max = 9, dynamic = { spare = 0 } }", "field 'dynamic.spare'"));
    EXPECT_TRUE(mentionsIn("{ max = 9, dynamic = { shrink_delay_ms = -1 } }",
                           "field 'dynamic.shrink_delay_ms'"));
    EXPECT_TRUE(mentionsIn("{ max = 9, dynamic = { colour = 1 } }", "field 'dynamic.colour'"));
    EXPECT_TRUE(mentionsIn("{ max = 3, names = { 'a', 'b', 'a' } }", "used more than once"));
    EXPECT_TRUE(read("{ max = 2, names = { 'a', 'b', 'a' } }")) << "names beyond max are ignored";
}

namespace {

std::expected<SDesktopProperties, std::vector<std::string>> readProperties(const std::string &table) {
    std::unique_ptr<lua_State, decltype(&lua_close)> L(luaL_newstate(), &lua_close);
    luaL_openlibs(L.get());
    const std::string code = "return " + table;
    if (luaL_dostring(L.get(), code.c_str()) != LUA_OK)
        ADD_FAILURE() << lua_tostring(L.get(), -1);
    const int top = lua_gettop(L.get());
    auto result = Lua::readProperties(L.get(), -1);
    EXPECT_EQ(lua_gettop(L.get()), top) << "stack not balanced";
    return result;
}

} // namespace

TEST(LuaReaderProperties, ReadsEveryField) {
    setenv("HOME", "/home/u", 1);
    const auto p = readProperties(R"({ layout = "master", layout_opts = { orientation = "left",
        mfact = 0.6, new_on_top = true, n = 2 }, gaps_in = 3, gaps_out = "0 8", border_size = 1,
        no_rounding = true, no_shadow = false, decorate = false, wallpaper = "~/w/a.jpg" })");
    ASSERT_TRUE(p) << p.error().front();
    EXPECT_EQ(p->layout, "master");
    EXPECT_EQ(p->layoutOpts, (std::map<std::string, std::string>{
                                 {"orientation", "left"}, {"mfact", "0.6"}, {"new_on_top", "true"}, {"n", "2"}}));
    EXPECT_EQ(p->gapsIn, (SGaps{3, 3, 3, 3}));
    EXPECT_EQ(p->gapsOut, (SGaps{0, 8, 0, 8}));
    EXPECT_EQ(p->borderSize, 1);
    EXPECT_EQ(p->noRounding, true);
    EXPECT_EQ(p->noShadow, false);
    EXPECT_EQ(p->decorate, false);
    EXPECT_EQ(p->wallpaper, "/home/u/w/a.jpg");
    EXPECT_TRUE(readProperties("{}")->empty());
}

TEST(LuaReaderProperties, Errors) {
    const auto p = readProperties(R"({ layout = 3, gaps_in = -1, gaps_out = "a b", border_size = -2,
        layout_opts = { x = {} }, colour = "red" })");
    ASSERT_FALSE(p);
    const auto &e = p.error();
    EXPECT_TRUE(mentions(e, "field 'layout': expected a string"));
    EXPECT_TRUE(mentions(e, "field 'gaps_in': must not be negative"));
    EXPECT_TRUE(mentions(e, "field 'gaps_out': 'a' is not an integer"));
    EXPECT_TRUE(mentions(e, "field 'layout_opts.x': expected a string, boolean or number"));
    EXPECT_TRUE(mentions(e, "field 'colour': unknown field"));
    EXPECT_TRUE(mentions(readProperties("{ border_size = -2 }").error(), "field 'border_size': must not be negative"));
    EXPECT_FALSE(readProperties("3"));
}

TEST(LuaReader, DesktopsTakeThePropertiesAsDefaults) {
    const auto c = read(R"({ count = 3, layout = "dwindle", gaps_out = 10, wallpaper = "/w.jpg" })");
    ASSERT_TRUE(c) << c.error().front();
    EXPECT_EQ(c->properties.layout, "dwindle");
    EXPECT_EQ(c->properties.gapsOut, (SGaps{10, 10, 10, 10}));
    EXPECT_EQ(c->properties.wallpaper, "/w.jpg");
    EXPECT_TRUE(mentions(read("{ border_size = -1 }").error(), "field 'border_size'"));
}

namespace {

std::expected<SScratchpadSpec, std::vector<std::string>> readScratchpad(const std::string &table) {
    std::unique_ptr<lua_State, decltype(&lua_close)> L(luaL_newstate(), &lua_close);
    luaL_openlibs(L.get());
    const std::string code = "return " + table;
    if (luaL_dostring(L.get(), code.c_str()) != LUA_OK)
        ADD_FAILURE() << lua_tostring(L.get(), -1);
    const int top = lua_gettop(L.get());
    auto result = Lua::readScratchpad(L.get(), -1);
    EXPECT_EQ(lua_gettop(L.get()), top) << "stack not balanced";
    return result;
}

} // namespace

TEST(LuaReaderScratchpad, ReadsItsCommand) {
    const auto spec = readScratchpad(R"({ exec = "kitty --class vdm-term" })");
    ASSERT_TRUE(spec);
    EXPECT_EQ(spec->exec, "kitty --class vdm-term");
    EXPECT_EQ(readScratchpad("nil"), SScratchpadSpec{}) << "no spec: no command";
    EXPECT_EQ(readScratchpad("{}"), SScratchpadSpec{});
}

TEST(LuaReaderScratchpad, RefusesWhatItDoesNotKnow) {
    EXPECT_TRUE(mentions(readScratchpad(R"({ exec = " " })").error(), "field 'exec': must not be empty"));
    EXPECT_TRUE(mentions(readScratchpad(R"({ exec = 3 })").error(), "field 'exec': expected a string"));
    EXPECT_TRUE(mentions(readScratchpad(R"({ size = "50%" })").error(), "field 'size': unknown field"));
    EXPECT_TRUE(mentions(readScratchpad(R"("kitty")").error(), "expected a table"));
}
