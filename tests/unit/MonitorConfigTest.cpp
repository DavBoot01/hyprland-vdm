#include "core/MonitorConfig.hpp"

#include "config/LuaReader.hpp"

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

SOutputDecl edid(std::string name, std::string model) {
    SOutputDecl o;
    o.name = std::move(name);
    o.model = std::move(model);
    return o;
}

SOutputDecl connector(std::string name, std::string conn) {
    SOutputDecl o;
    o.name = std::move(name);
    o.connector = std::move(conn);
    return o;
}

SProfileEntry entry(std::string output) {
    SProfileEntry e;
    e.output = std::move(output);
    return e;
}

SProfileDecl profile(std::string name, std::vector<SProfileEntry> entries) {
    return SProfileDecl{std::move(name), std::move(entries), std::nullopt};
}

template <typename T, typename F>
auto readLua(const std::string &table, F reader) {
    std::unique_ptr<lua_State, decltype(&lua_close)> L(luaL_newstate(), &lua_close);
    luaL_openlibs(L.get());
    const std::string code = "return " + table;
    if (luaL_dostring(L.get(), code.c_str()) != LUA_OK)
        ADD_FAILURE() << lua_tostring(L.get(), -1);
    return reader(L.get(), -1);
}

} // namespace

TEST(Modes, ValidAndInvalid) {
    for (const auto *m : {"preferred", "highres", "highrr", "1920x1080", "2560x1440@59.95"})
        EXPECT_TRUE(isValidMode(m)) << m;
    for (const auto *m :
         {"", "1920", "1920x", "x1080", "0x1080", "1920x1080@", "1920x1080@0", "big"})
        EXPECT_FALSE(isValidMode(m)) << m;
}

TEST(Positions, Parse) {
    EXPECT_EQ(parsePosition("2560x0"), (SPosition{2560, 0}));
    EXPECT_EQ(parsePosition("-1920x0"), (SPosition{-1920, 0}));
    EXPECT_FALSE(parsePosition("2560"));
    EXPECT_FALSE(parsePosition("ax0"));
}

TEST(OutputValidation, OnlyOneLid) {
    auto panel = connector("embedded", "eDP-1");
    panel.lid = true;
    EXPECT_TRUE(validateOutput(panel, {edid("home_1", "MSI MD271QP")}, {}).empty());
    auto second = connector("other", "eDP-2");
    second.lid = true;
    EXPECT_TRUE(mentions(validateOutput(second, {panel}, {}),
                         "field 'lid': only one output can have a lid ('embedded' has it)"));
}

TEST(OutputValidation, Accepted) {
    EXPECT_TRUE(validateOutput(edid("home_1", "MSI MD271QP"), {}, {}).empty());
    EXPECT_TRUE(validateOutput(connector("embedded", "eDP-1"), {}, {}).empty());
}

TEST(OutputValidation, Errors) {
    const SDesktopsConfig desktops;
    EXPECT_TRUE(
        mentions(validateOutput(edid("a", "X"), {edid("a", "Y")}, desktops), "already declared"));

    auto both = edid("b", "X");
    both.connector = "DP-1";
    EXPECT_TRUE(mentions(validateOutput(both, {}, desktops), "not both"));

    SOutputDecl none;
    none.name = "c";
    EXPECT_TRUE(mentions(validateOutput(none, {}, desktops), "a selector is needed"));

    auto bad = edid("d", "X");
    bad.mode = "1920";
    bad.scale = -1;
    bad.transform = 8;
    const auto errors = validateOutput(bad, {}, desktops);
    EXPECT_TRUE(mentions(errors, "field 'mode'"));
    EXPECT_TRUE(mentions(errors, "field 'scale'"));
    EXPECT_TRUE(mentions(errors, "field 'transform'"));
}

TEST(OutputValidation, Lanes) {
    SDesktopsConfig desktops; // max_slots 4
    auto bound = edid("tv", "X");
    bound.binding = eBinding::Output;
    EXPECT_TRUE(mentions(validateOutput(bound, {}, desktops), "field 'lane' is required"));

    bound.lane = 2;
    EXPECT_TRUE(mentions(validateOutput(bound, {}, desktops), "reserved for slots"));

    bound.lane = 10;
    EXPECT_TRUE(validateOutput(bound, {}, desktops).empty());

    auto other = edid("proj", "Y");
    other.binding = eBinding::Output;
    other.lane = 10;
    EXPECT_TRUE(mentions(validateOutput(other, {bound}, desktops),
                         "lane 10 is already used by output 'tv'"));

    auto slotWithLane = edid("x", "Z");
    slotWithLane.lane = 12;
    EXPECT_TRUE(mentions(validateOutput(slotWithLane, {}, desktops), "only applies"));

    bound.lane = 30'000'000;
    EXPECT_TRUE(mentions(validateOutput(bound, {}, desktops), "above"));
}

TEST(OutputValidation, LanesRecheckedWhenDesktopsComeLater) {
    auto bound = edid("tv", "X");
    bound.binding = eBinding::Output;
    bound.lane = 5;
    SDesktopsConfig desktops;
    desktops.maxSlots = 8;
    EXPECT_TRUE(mentions(validateLanes({bound}, desktops), "reserved for slots"));
    desktops.maxSlots = 4;
    EXPECT_TRUE(validateLanes({bound}, desktops).empty());
}

TEST(ProfileValidation, Accepted) {
    const std::vector<SOutputDecl> outputs{edid("home_1", "A"), edid("home_2", "B"),
                                           connector("embedded", "eDP-1")};
    auto off = entry("embedded");
    off.disabled = true;
    EXPECT_TRUE(
        validateProfile(profile("home", {entry("home_1"), entry("home_2"), off}), outputs, {})
            .empty());
}

TEST(ProfileValidation, Errors) {
    const std::vector<SOutputDecl> outputs{edid("a", "A"), edid("b", "B")};
    const auto existing = profile("p", {entry("a")});

    EXPECT_TRUE(mentions(validateProfile(profile("p", {entry("a")}), outputs, {existing}),
                         "already declared"));
    EXPECT_TRUE(mentions(validateProfile(profile("q", {}), outputs, {}), "at least one entry"));
    EXPECT_TRUE(mentions(validateProfile(profile("q", {entry("zz")}), outputs, {}),
                         "'zz' is not declared"));
    EXPECT_TRUE(mentions(validateProfile(profile("q", {entry("a"), entry("a")}), outputs, {}),
                         "listed twice"));

    auto off = entry("a");
    off.disabled = true;
    EXPECT_TRUE(mentions(validateProfile(profile("q", {off}), outputs, {}),
                         "at least one output must be enabled"));

    auto self = entry("a");
    self.mirrorOf = "a";
    EXPECT_TRUE(mentions(validateProfile(profile("q", {self, entry("b")}), outputs, {}),
                         "cannot mirror itself"));

    auto toDisabled = entry("b");
    toDisabled.mirrorOf = "a";
    EXPECT_TRUE(mentions(validateProfile(profile("q", {off, toDisabled}), outputs, {}),
                         "must be an enabled output"));

    auto toOutside = entry("b");
    toOutside.mirrorOf = "c";
    EXPECT_TRUE(mentions(validateProfile(profile("q", {entry("a"), toOutside}), outputs, {}),
                         "mirror_of 'c'"));

    auto disabledMirror = entry("b");
    disabledMirror.disabled = true;
    disabledMirror.mirrorOf = "a";
    EXPECT_TRUE(mentions(validateProfile(profile("q", {entry("a"), disabledMirror}), outputs, {}),
                         "cannot mirror"));

    auto badMode = entry("a");
    badMode.mode = "huge";
    badMode.transform = 9;
    const auto errors = validateProfile(profile("q", {badMode}), outputs, {});
    EXPECT_TRUE(mentions(errors, "mode 'huge'"));
    EXPECT_TRUE(mentions(errors, "transform"));
}

TEST(ProfileValidation, ExtraMirror) {
    const std::vector<SOutputDecl> outputs{edid("a", "A")};
    auto p = profile("q", {entry("a")});
    p.extra = SExtraPolicy{};
    p.extra->action = "mirror";
    EXPECT_TRUE(mentions(validateProfile(p, outputs, {}), "needs mirror_of"));
    p.extra->mirrorOf = "zz";
    EXPECT_TRUE(mentions(validateProfile(p, outputs, {}), "mirror_of 'zz'"));
    p.extra->mirrorOf = "a";
    EXPECT_TRUE(validateProfile(p, outputs, {}).empty());
}

TEST(OutputReader, ReadsEveryField) {
    const auto o = readLua<SOutputDecl>(R"({ make = " Microstep ", model = "MSI MD271QP",
        serial = "PA4H351900031", mode = "2560x1440@59.95", scale = 1.25, transform = 1, vrr = 2,
        binding = "output", lane = 10 })",
                                        Lua::readOutput);
    ASSERT_TRUE(o) << o.error().front();
    EXPECT_EQ(o->make, "Microstep"); // trimmed
    EXPECT_EQ(o->serial, "PA4H351900031");
    EXPECT_EQ(o->scale, 1.25);
    EXPECT_EQ(o->transform, 1);
    EXPECT_EQ(o->vrr, 2);
    EXPECT_EQ(o->binding, eBinding::Output);
    EXPECT_EQ(o->lane, 10);
    EXPECT_EQ(
        readLua<SOutputDecl>(R"({ connector = "eDP-1", scale = "auto" })", Lua::readOutput)->scale,
        0);
}

TEST(OutputReader, Errors) {
    const auto o = readLua<SOutputDecl>(
        R"({ modle = "x", scale = -2, binding = "monitor", lane = -1 })", Lua::readOutput);
    ASSERT_FALSE(o);
    EXPECT_TRUE(mentions(o.error(), "field 'modle': unknown field"));
    EXPECT_TRUE(mentions(o.error(), "field 'scale'"));
    EXPECT_TRUE(mentions(o.error(), "field 'binding'"));
    EXPECT_TRUE(mentions(o.error(), "field 'lane': must not be negative"));
}

TEST(ProfileReader, ReadsEntriesInOrder) {
    const auto p = readLua<SProfileDecl>(R"({ outputs = {
        { output = "work_1", position = "0x0" },
        { output = "work_2", position = "3840x0", group = "side", mode = "1920x1080", scale = "auto" },
        { output = "embedded", static = true },
        { output = "tv", mirror_of = "work_1" },
        { output = "old", disabled = true } },
      extra = { action = "mirror", mirror_of = "work_1" } })",
                                         Lua::readProfile);
    ASSERT_TRUE(p) << p.error().front();
    ASSERT_EQ(p->outputs.size(), 5U);
    EXPECT_EQ(p->outputs[0].position, (SPosition{0, 0}));
    EXPECT_EQ(p->outputs[1].group, "side");
    EXPECT_EQ(p->outputs[1].scale, 0);
    EXPECT_FALSE(p->outputs[2].position); // auto
    EXPECT_TRUE(p->outputs[2].isStatic);
    EXPECT_EQ(p->outputs[3].mirrorOf, "work_1");
    EXPECT_TRUE(p->outputs[4].disabled);
    ASSERT_TRUE(p->extra);
    EXPECT_EQ(p->extra->mirrorOf, "work_1");
}

TEST(ProfileReader, Errors) {
    const auto p = readLua<SProfileDecl>(R"({ outputs = { { position = "here" }, 3,
        { output = "a", colour = 1, group = "" } }, extras = {} })",
                                         Lua::readProfile);
    ASSERT_FALSE(p);
    EXPECT_TRUE(mentions(p.error(), "outputs[1]': missing field 'output'"));
    EXPECT_TRUE(mentions(p.error(), "outputs[1].position"));
    EXPECT_TRUE(mentions(p.error(), "outputs[2]': expected a table"));
    EXPECT_TRUE(mentions(p.error(), "outputs[3].colour': unknown field"));
    EXPECT_TRUE(mentions(p.error(), "outputs[3].group': must not be empty"));
    EXPECT_TRUE(mentions(p.error(), "field 'extras': unknown field"));
}
