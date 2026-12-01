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
        swipe = { fingers = 4, distance = 200, invert = true } })");
    ASSERT_TRUE(config) << config.error().front();
    EXPECT_EQ(config->count, 3);
    EXPECT_EQ(config->names, (std::vector<std::string>{"Main", "Web"}));
    EXPECT_EQ(config->stride, 50);
    EXPECT_EQ(config->maxSlots, 2);
    EXPECT_EQ(config->binding, eBinding::Output);
    EXPECT_FALSE(config->wrap);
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
