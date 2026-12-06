#include "config/LuaReader.hpp"
#include "core/AppRules.hpp"

#include <gtest/gtest.h>

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

#include <memory>

using namespace VDM;

namespace {

bool mentions(const std::vector<std::string> &errors, const std::string &text) {
    for (const auto &e : errors)
        if (e.find(text) != std::string::npos)
            return true;
    return false;
}

SAppRule rule(int desktop, SAppTarget target = {}) {
    SAppRule r;
    r.name = "mail";
    r.match = {{"class", "thunderbird"}};
    r.desktop = desktop;
    r.target = std::move(target);
    return r;
}

/** @brief laptop eDP-1 (slot 0, main), DP-2 (slot 1, work), DP-3 static. */
CDesktopModel profileModel() {
    CDesktopModel m;
    m.configure({});
    m.setSlots({{.connector = "eDP-1", .declaration = "laptop"},
                {.connector = "DP-2", .group = "work", .declaration = "left"},
                {.connector = "DP-3", .isStatic = true}});
    return m;
}

const std::vector<std::pair<std::string, std::string>> DECLARED = {{"laptop", "eDP-1"},
                                                                     {"left", "DP-2"}};

template <typename T>
using LuaResult = std::expected<T, std::vector<std::string>>;

template <typename T>
LuaResult<T> readLua(const std::string &table, LuaResult<T> (*reader)(lua_State *, int)) {
    std::unique_ptr<lua_State, decltype(&lua_close)> L(luaL_newstate(), &lua_close);
    luaL_openlibs(L.get());
    const std::string code = "return " + table;
    if (luaL_dostring(L.get(), code.c_str()) != LUA_OK)
        ADD_FAILURE() << lua_tostring(L.get(), -1);
    const int top = lua_gettop(L.get());
    auto result = reader(L.get(), -1);
    EXPECT_EQ(lua_gettop(L.get()), top) << "stack not balanced";
    return result;
}

} // namespace

TEST(AppRules, ValidRuleHasNoErrors) {
    EXPECT_TRUE(validateAppRule(rule(4), {}, {}, {}).empty());
    EXPECT_TRUE(validateAppRule(rule(1, {SAppTarget::eKind::Slot, 3, ""}), {}, {}, {}).empty());
    EXPECT_TRUE(
        validateAppRule(rule(1, {SAppTarget::eKind::Output, 0, "DP-2"}), {}, {}, {}).empty());
}

TEST(AppRules, ChecksDesktopSlotOutputAndName) {
    SDesktopsConfig desktops;
    desktops.count = 5;
    EXPECT_TRUE(mentions(validateAppRule(rule(6), {}, {}, desktops), "no desktop 6"));
    EXPECT_TRUE(mentions(validateAppRule(rule(0), {}, {}, desktops), "no desktop 0"));
    EXPECT_TRUE(mentions(
        validateAppRule(rule(1, {SAppTarget::eKind::Slot, 4, ""}), {}, {}, desktops), "0..3"));
    EXPECT_TRUE(mentions(
        validateAppRule(rule(1, {SAppTarget::eKind::Output, 0, "laptop"}), {}, {}, desktops),
        "no output named 'laptop'"));
    SOutputDecl laptop;
    laptop.name = "laptop";
    EXPECT_TRUE(
        validateAppRule(rule(1, {SAppTarget::eKind::Output, 0, "laptop"}), {}, {laptop}, desktops)
            .empty());
    EXPECT_TRUE(mentions(validateAppRule(rule(1), {rule(2)}, {}, desktops), "already declared"));
    auto noMatch = rule(1);
    noMatch.match.clear();
    EXPECT_TRUE(mentions(validateAppRule(noMatch, {}, {}, desktops), "field 'match'"));
}

TEST(AppRules, ResolvesEveryTargetKind) {
    const auto m = profileModel();
    const auto slot = resolvePlacement(4, {SAppTarget::eKind::Slot, 1, ""}, m, DECLARED, {});
    ASSERT_TRUE(slot);
    EXPECT_EQ(slot->workspace, 104);
    EXPECT_EQ(slot->connector, "DP-2");
    EXPECT_FALSE(slot->fallback);

    const auto output =
        resolvePlacement(3, {SAppTarget::eKind::Output, 0, "laptop"}, m, DECLARED, {});
    ASSERT_TRUE(output);
    EXPECT_EQ(output->workspace, 3);
    EXPECT_EQ(output->connector, "eDP-1");

    const auto connector =
        resolvePlacement(3, {SAppTarget::eKind::Output, 0, "DP-2"}, m, DECLARED, {});
    ASSERT_TRUE(connector);
    EXPECT_EQ(connector->workspace, 103);

    const auto group = resolvePlacement(2, {SAppTarget::eKind::Group, 0, "work"}, m, DECLARED, {});
    ASSERT_TRUE(group);
    EXPECT_EQ(group->workspace, 102);

    const auto focused = resolvePlacement(5, {}, m, DECLARED, std::string("DP-2"));
    ASSERT_TRUE(focused);
    EXPECT_EQ(focused->workspace, 105);
}

TEST(AppRules, StaticSlotUsesItsOnlyWorkspace) {
    const auto m = profileModel();
    const auto p = resolvePlacement(4, {SAppTarget::eKind::Output, 0, "DP-3"}, m, DECLARED, {});
    ASSERT_TRUE(p);
    EXPECT_EQ(p->workspace, 201);
    EXPECT_EQ(p->desktop, 1);
}

TEST(AppRules, MissingTargetFallsBackToTheFirstMainSlot) {
    const auto m = profileModel();
    for (const auto &target :
         {SAppTarget{SAppTarget::eKind::Output, 0, "projector"},
          SAppTarget{SAppTarget::eKind::Group, 0, "nowhere"},
          SAppTarget{SAppTarget::eKind::Slot, 3, ""}}) {
        const auto p = resolvePlacement(2, target, m, DECLARED, {});
        ASSERT_TRUE(p) << describeTarget(target);
        EXPECT_TRUE(p->fallback);
        EXPECT_EQ(p->connector, "eDP-1");
        EXPECT_EQ(p->workspace, 2);
    }
}

TEST(AppRules, FocusedOutputNotManagedLeavesItToHyprland) {
    const auto m = profileModel();
    EXPECT_FALSE(resolvePlacement(2, {}, m, DECLARED, std::string("HDMI-A-1")));
    EXPECT_FALSE(resolvePlacement(2, {}, m, DECLARED, std::nullopt));
    EXPECT_FALSE(resolvePlacement(99, {SAppTarget::eKind::Slot, 0, ""}, m, DECLARED, {}));
}

TEST(AppRules, DescribesTargets) {
    EXPECT_EQ(describeTarget({}), "focused output");
    EXPECT_EQ(describeTarget({SAppTarget::eKind::Slot, 2, ""}), "slot 2");
    EXPECT_EQ(describeTarget({SAppTarget::eKind::Group, 0, "work"}), "group work");
}

TEST(AppRuleReader, ReadsEveryField) {
    const auto r = readLua<SAppRule>(
        R"({ name = "mail", match = { class = "thunderbird", xwayland = false, pid = 7 },
             desktop = 4, output = "laptop", follow = true })",
        &Lua::readAppRule);
    ASSERT_TRUE(r) << r.error().front();
    EXPECT_EQ(r->name, "mail");
    EXPECT_EQ(r->desktop, 4);
    EXPECT_TRUE(r->follow);
    EXPECT_EQ(r->target, (SAppTarget{SAppTarget::eKind::Output, 0, "laptop"}));
    const std::vector<std::pair<std::string, std::string>> match = {
        {"class", "thunderbird"}, {"pid", "7"}, {"xwayland", "false"}};
    EXPECT_EQ(r->match, match);
}

TEST(AppRuleReader, ReportsMissingAndConflictingFields) {
    const auto r =
        readLua<SAppRule>(R"({ slot = 0, group = "work", colour = 1 })", &Lua::readAppRule);
    ASSERT_FALSE(r);
    EXPECT_TRUE(mentions(r.error(), "field 'match': required"));
    EXPECT_TRUE(mentions(r.error(), "field 'desktop': required"));
    EXPECT_TRUE(mentions(r.error(), "at most one of slot, output and group"));
    EXPECT_TRUE(mentions(r.error(), "field 'colour': unknown field"));
    const auto badMatch =
        readLua<SAppRule>(R"({ desktop = 1, match = { class = {} } })", &Lua::readAppRule);
    ASSERT_FALSE(badMatch);
    EXPECT_TRUE(mentions(badMatch.error(), "match.class"));
}

TEST(AppRuleReader, StickyRulesHaveNoDesktopTargetOrFollow) {
    const auto r = readLua<SAppRule>(R"({ match = { class = "mpv" }, sticky = true })",
                                     &Lua::readAppRule);
    ASSERT_TRUE(r) << r.error().front();
    EXPECT_TRUE(r->sticky);
    EXPECT_TRUE(validateAppRule(*r, {}, {}, {}).empty());
    const auto bad = readLua<SAppRule>(
        R"({ match = { class = "mpv" }, sticky = true, desktop = 2, follow = true, slot = 0 })",
        &Lua::readAppRule);
    ASSERT_FALSE(bad);
    EXPECT_TRUE(mentions(bad.error(), "field 'desktop': not with sticky"));
    EXPECT_TRUE(mentions(bad.error(), "field 'follow': not with sticky"));
    EXPECT_TRUE(mentions(bad.error(), "field 'slot': not with sticky"));
    const auto notSticky =
        readLua<SAppRule>(R"({ match = { class = "mpv" }, sticky = false })", &Lua::readAppRule);
    ASSERT_FALSE(notSticky);
    EXPECT_TRUE(mentions(notSticky.error(), "field 'desktop': required"));
}

TEST(AppRuleReader, ReadsExecOptions) {
    const auto none = readLua<Lua::SPlacementSpec>("nil", &Lua::readPlacement);
    ASSERT_TRUE(none);
    EXPECT_FALSE(none->desktop);
    EXPECT_EQ(none->target.kind, SAppTarget::eKind::Focused);
    const auto opts = readLua<Lua::SPlacementSpec>(R"({ desktop = 3, group = "work", follow = true })",
                                                   &Lua::readPlacement);
    ASSERT_TRUE(opts);
    EXPECT_EQ(opts->desktop, 3);
    EXPECT_TRUE(opts->follow);
    EXPECT_EQ(opts->target, (SAppTarget{SAppTarget::eKind::Group, 0, "work"}));
    EXPECT_FALSE(readLua<Lua::SPlacementSpec>(R"({ window = "0x1" })", &Lua::readPlacement));
}

TEST(AppRules, ADesktopNotThereYetFallsBackToTheLastOne) {
    SDesktopsConfig config;
    config.min = 2;
    config.max = 6;
    CDesktopModel m;
    m.configure(config);
    m.setSlots({{.connector = "eDP-1", .declaration = "laptop"}});
    EXPECT_TRUE(validateAppRule(rule(6), {}, {}, config).empty()) << "up to max";
    EXPECT_FALSE(validateAppRule(rule(7), {}, {}, config).empty());
    const auto p = resolvePlacement(5, {SAppTarget::eKind::Slot, 0, ""}, m, DECLARED, {});
    ASSERT_TRUE(p);
    EXPECT_TRUE(p->desktopFallback);
    EXPECT_EQ(p->workspace, 2);
    m.setCount(5);
    const auto there = resolvePlacement(5, {SAppTarget::eKind::Slot, 0, ""}, m, DECLARED, {});
    ASSERT_TRUE(there);
    EXPECT_FALSE(there->desktopFallback);
    EXPECT_EQ(there->workspace, 5);
}
