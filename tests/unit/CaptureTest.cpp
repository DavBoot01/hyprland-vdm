#include "core/Capture.hpp"

#include "config/LuaReader.hpp"
#include "core/Selection.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <lua.hpp>
#include <memory>

using namespace VDM;

namespace {

SOutputDecl decl(std::string name, std::string model, std::string serial, std::string mode) {
    SOutputDecl d;
    d.name = std::move(name);
    d.make = "Microstep";
    d.model = std::move(model);
    d.serial = std::move(serial);
    d.mode = std::move(mode);
    return d;
}

SProfileEntry at(std::string output, std::optional<SPosition> position = std::nullopt) {
    SProfileEntry e;
    e.output = std::move(output);
    e.position = position;
    return e;
}

// Part of the configuration of configuration.md: the panel and the two home monitors.
std::vector<SOutputDecl> declarations() {
    SOutputDecl embedded;
    embedded.name = "embedded";
    embedded.connector = "eDP-1";
    embedded.mode = "1920x1080@60.05";
    embedded.scale = 1;
    auto home1 = decl("home_1", "MSI MD271QP", "PA4H351900031", "2560x1440@59.95");
    auto home2 = decl("home_2", "MSI MD271QP", "PA4H351700135", "2560x1440@59.95");
    home1.scale = home2.scale = 1;
    return {embedded, home1, home2};
}

std::vector<SProfileDecl> profiles() {
    auto off = at("embedded");
    off.disabled = true;
    SExtraPolicy mirror;
    mirror.action = "mirror";
    mirror.mirrorOf = "home_1";
    auto side = at("embedded", SPosition{2560, 0});
    side.isStatic = true;
    return {{"home", {at("home_1", SPosition{0, 0}), at("home_2", SPosition{2560, 0}), off}, mirror},
            {"side", {at("home_1", SPosition{0, 0}), side}, std::nullopt},
            {"alone", {at("embedded", SPosition{0, 0})}, std::nullopt}};
}

SCapturedOutput embedded(SPosition position = {0, 0}) {
    SCapturedOutput o;
    o.identity = {"eDP-1", "", "", "", 1920, 1080};
    o.pixelWidth = 1920;
    o.pixelHeight = 1080;
    o.refresh = 60.049;
    o.preferredRefresh = 60.049;
    o.position = position;
    return o;
}

SCapturedOutput home(int which, std::string connector, SPosition position) {
    SCapturedOutput o;
    o.identity = {std::move(connector), "Microstep", "MSI MD271QP",
                  which == 1 ? "PA4H351900031" : "PA4H351700135", 2560, 1440};
    o.pixelWidth = 2560;
    o.pixelHeight = 1440;
    o.refresh = 59.951;
    o.preferredRefresh = 59.951;
    o.position = position;
    return o;
}

SCapturedOutput unknown(std::string connector, SPosition position) {
    SCapturedOutput o;
    o.identity = {std::move(connector), "Dell", "U2720Q", "ABC123", 3840, 2160};
    o.pixelWidth = 3840;
    o.pixelHeight = 2160;
    o.refresh = 60;
    o.preferredRefresh = 60;
    o.scale = 1.5;
    o.position = position;
    return o;
}

SCapture run(std::string name, std::vector<SCapturedOutput> outputs, bool lidClosed = false,
             std::vector<SOutputDecl> decls = declarations()) {
    return capture({std::move(name), std::move(outputs), std::move(decls), profiles(), lidClosed});
}

std::string text(const SCapture &c) { return c.text(); }

// ── Round trip: the text runs through the plugin's own readers ──────────────────────────
struct SParsed {
    std::vector<SOutputDecl> outputs;
    std::vector<SProfileDecl> profiles;
    std::vector<std::string> errors;
};
SParsed *g_parsed = nullptr;

template <typename T, typename Reader, typename Check>
int declare(lua_State *L, std::vector<T> &list, Reader read, Check check) {
    auto value = read(L, 2);
    if (!value) {
        for (const auto &e : value.error())
            g_parsed->errors.push_back(e);
        return 0;
    }
    value->name = lua_tostring(L, 1);
    for (const auto &e : check(*value))
        g_parsed->errors.push_back(e);
    // The pasted profile replaces the one of the same name, where it was.
    const auto same = std::ranges::find(list, value->name, &T::name);
    if (same != list.end())
        *same = std::move(*value);
    else
        list.push_back(std::move(*value));
    return 0;
}

int outputFn(lua_State *L) {
    return declare(L, g_parsed->outputs, Lua::readOutput, [](const SOutputDecl &o) {
        return validateOutput(o, g_parsed->outputs, SDesktopsConfig{});
    });
}

int profileFn(lua_State *L) {
    return declare(L, g_parsed->profiles, Lua::readProfile, [](const SProfileDecl &p) {
        auto others = g_parsed->profiles;
        std::erase_if(others, [&](const auto &o) { return o.name == p.name; });
        return validateProfile(p, g_parsed->outputs, others);
    });
}

SParsed paste(const SCapture &c, std::vector<SOutputDecl> decls = declarations()) {
    SParsed parsed{std::move(decls), profiles(), {}};
    g_parsed = &parsed;
    std::unique_ptr<lua_State, decltype(&lua_close)> L(luaL_newstate(), &lua_close);
    luaL_openlibs(L.get());
    lua_newtable(L.get());
    lua_pushcfunction(L.get(), outputFn);
    lua_setfield(L.get(), -2, "output");
    lua_pushcfunction(L.get(), profileFn);
    lua_setfield(L.get(), -2, "profile");
    lua_setglobal(L.get(), "vdm");
    if (luaL_dostring(L.get(), c.text().c_str()) != LUA_OK)
        parsed.errors.push_back(lua_tostring(L.get(), -1));
    g_parsed = nullptr;
    return parsed;
}

const SOutputPlan &plan(const SSelection &s, const std::string &connector) {
    const auto it = std::ranges::find(s.outputs, connector, &SOutputPlan::connector);
    EXPECT_NE(it, s.outputs.end()) << connector;
    return *it;
}

std::vector<SConnectedOutput> identities(const std::vector<SCapturedOutput> &outputs) {
    std::vector<SConnectedOutput> c;
    for (const auto &o : outputs)
        c.push_back(o.identity);
    return c;
}

} // namespace

TEST(Capture, ModesAndScalesAsHyprlandUsesThem) {
    EXPECT_EQ(captureMode(2560, 1440, 59.951), "2560x1440@59.95");
    EXPECT_EQ(captureMode(1920, 1080, 60), "1920x1080@60.00");
    EXPECT_EQ(captureScale(1), "1");
    EXPECT_EQ(captureScale(1.25), "1.25");
    EXPECT_EQ(std::stod(captureScale(4.0 / 3.0)), 4.0 / 3.0);
}

TEST(Capture, SwappedMonitorsReplaceTheProfileAndKeepItsExtra) {
    auto panel = embedded();
    panel.enabled = false;
    const auto c = run("home", {panel, home(1, "DP-4", {2560, 0}), home(2, "DP-3", {0, 0})});
    EXPECT_EQ(text(c), "-- replaces profile \"home\"\n"
                       "vdm.profile(\"home\", { outputs = {\n"
                       "    { output = \"home_2\", position = \"0x0\" },\n"
                       "    { output = \"home_1\", position = \"2560x0\" },\n"
                       "    { output = \"embedded\", disabled = true },\n"
                       "}, extra = { action = \"mirror\", mirror_of = \"home_1\" } })\n");
    EXPECT_TRUE(c.warnings.empty());
}

TEST(Capture, UnknownDisplayGetsADeclarationWithItsSettings) {
    const auto c = run("desk", {embedded(), unknown("DP-1", {1920, 0})});
    EXPECT_EQ(text(c),
              "vdm.output(\"dp_1\", { make = \"Dell\", model = \"U2720Q\", serial = \"ABC123\", "
              "mode = \"3840x2160@60.00\", scale = 1.5 })\n"
              "vdm.profile(\"desk\", { outputs = {\n"
              "    { output = \"embedded\", position = \"0x0\" },\n"
              "    { output = \"dp_1\", position = \"1920x0\" },\n"
              "} })\n");
}

TEST(Capture, NewNamesDoNotClashWithDeclarations) {
    auto decls = declarations();
    decls.push_back(decl("dp_1", "Other", "X", "preferred"));
    const auto c = run("desk", {embedded(), unknown("DP-1", {1920, 0})}, false, decls);
    EXPECT_NE(text(c).find("vdm.output(\"dp_1_2\""), std::string::npos) << text(c);
}

TEST(Capture, SlotsGoFromLeftToRightThenMirrorsThenDisabled) {
    auto top = home(1, "DP-4", {0, 0});
    auto below = home(2, "DP-3", {0, 1440});
    auto panel = embedded({2560, 0});
    auto c = run("stack", {panel, below, top});
    const auto t = text(c);
    EXPECT_LT(t.find("\"home_1\""), t.find("\"home_2\"")) << t; // same x: above first
    EXPECT_LT(t.find("\"home_2\""), t.find("\"embedded\"")) << t;

    auto mirroring = home(2, "DP-3", {0, 0});
    mirroring.mirrorOf = "DP-4";
    auto off = embedded();
    off.enabled = false;
    c = run("home", {off, mirroring, home(1, "DP-4", {0, 0})});
    EXPECT_EQ(text(c), "-- replaces profile \"home\"\n"
                       "vdm.profile(\"home\", { outputs = {\n"
                       "    { output = \"home_1\", position = \"0x0\" },\n"
                       "    { output = \"home_2\", mirror_of = \"home_1\" },\n"
                       "    { output = \"embedded\", disabled = true },\n"
                       "}, extra = { action = \"mirror\", mirror_of = \"home_1\" } })\n");
}

TEST(Capture, OnlyWhatDiffersFromTheDeclaration) {
    auto rotated = home(1, "DP-4", {0, 0});
    rotated.transform = 1;
    rotated.scale = 1.25;
    rotated.vrr = true;
    auto slower = home(2, "DP-3", {1152, 0});
    slower.refresh = 30;
    auto c = run("odd", {rotated, slower});
    EXPECT_NE(text(c).find("{ output = \"home_1\", position = \"0x0\", scale = 1.25, "
                           "transform = 1, vrr = 1 }"),
              std::string::npos)
        << text(c);
    EXPECT_NE(text(c).find("{ output = \"home_2\", position = \"1152x0\", "
                           "mode = \"2560x1440@30.00\" }"),
              std::string::npos)
        << text(c);

    // Scale auto in the declaration: the scale is always written.
    auto decls = declarations();
    decls[1].scale = 0;
    c = run("auto", {home(1, "DP-4", {0, 0})}, false, decls);
    EXPECT_NE(text(c).find("position = \"0x0\", scale = 1 }"), std::string::npos) << text(c);

    // Mode preferred: written unless the current mode is the preferred one.
    decls = declarations();
    decls[1].mode = "preferred";
    c = run("pref", {home(1, "DP-4", {0, 0})}, false, decls);
    EXPECT_EQ(text(c).find("mode ="), std::string::npos) << text(c);
    auto fast = home(1, "DP-4", {0, 0});
    fast.refresh = 143.97;
    c = run("pref", {fast}, false, decls);
    EXPECT_NE(text(c).find("mode = \"2560x1440@143.97\""), std::string::npos) << text(c);
}

TEST(Capture, ClosedLidLeavesThePanelOut) {
    auto decls = declarations();
    decls[0].lid = true;
    auto c = run("docked", {embedded({5120, 0}), home(1, "DP-4", {0, 0}), home(2, "DP-3", {2560, 0})},
                 true, decls);
    EXPECT_EQ(c.lines.front(), "-- the lid is closed: embedded is left out of the profile");
    EXPECT_EQ(text(c).find("\"embedded\""), std::string::npos) << text(c);

    // Re-capturing a profile that lists the panel: with the lid closed nothing is known of
    // the panel, so its entry stays as it was, at its place (here last, disabled).
    c = run("home", {embedded(), home(1, "DP-4", {2560, 0}), home(2, "DP-3", {0, 0})}, true, decls);
    EXPECT_EQ(text(c), "-- the lid is closed: embedded keeps its entry of profile \"home\"\n"
                       "-- replaces profile \"home\"\n"
                       "vdm.profile(\"home\", { outputs = {\n"
                       "    { output = \"home_2\", position = \"0x0\" },\n"
                       "    { output = \"home_1\", position = \"2560x0\" },\n"
                       "    { output = \"embedded\", disabled = true },\n"
                       "}, extra = { action = \"mirror\", mirror_of = \"home_1\" } })\n");
    const auto parsed = paste(c, decls);
    EXPECT_TRUE(parsed.errors.empty());

    // Alone, the panel stays (as selection keeps it).
    c = run("alone2", {embedded()}, true, decls);
    EXPECT_NE(text(c).find("\"embedded\""), std::string::npos) << text(c);
}

TEST(Capture, GroupsAndStaticOutputsOfTheReplacedProfile) {
    const auto c = run("side", {home(1, "DP-4", {0, 0}), embedded({2560, 0})});
    EXPECT_NE(text(c).find("{ output = \"embedded\", position = \"2560x0\", static = true }"),
              std::string::npos)
        << text(c);
    EXPECT_EQ(text(c).find("extra"), std::string::npos) << text(c);
}

TEST(Capture, WarnsAboutAnEarlierExactMatchNoEdidAndTwins) {
    auto panel = embedded();
    panel.enabled = false;
    // "home" lists the same three displays and comes first.
    auto c = run("evening", {panel, home(1, "DP-4", {0, 0}), home(2, "DP-3", {2560, 0})});
    ASSERT_EQ(c.warnings.size(), 1u);
    EXPECT_NE(c.warnings[0].find("profile \"home\" matches these displays exactly"),
              std::string::npos);
    EXPECT_EQ(c.lines.front().rfind("-- warning: ", 0), 0u);

    // Replacing "home" itself: no warning, it is the first.
    EXPECT_TRUE(run("home", {panel, home(1, "DP-4", {0, 0}), home(2, "DP-3", {2560, 0})})
                    .warnings.empty());

    auto bare = unknown("HDMI-A-1", {1920, 0});
    bare.identity.make = bare.identity.model = bare.identity.serial = "";
    c = run("bare", {embedded(), bare});
    ASSERT_EQ(c.warnings.size(), 1u);
    EXPECT_NE(c.warnings[0].find("HDMI-A-1 reports no EDID data"), std::string::npos);

    auto decls = declarations();
    decls[1].serial.reset(); // both declarations now match both monitors
    decls[2].serial.reset();
    c = run("twins", {home(1, "DP-4", {0, 0}), home(2, "DP-3", {2560, 0})}, false, decls);
    EXPECT_FALSE(c.warnings.empty());
}

TEST(Capture, RoundTripSelectsTheCapturedLayout) {
    struct SCase {
        std::string name;
        std::vector<SCapturedOutput> outputs;
    };
    auto off = embedded();
    off.enabled = false;
    auto rotated = home(1, "DP-4", {0, 0});
    rotated.transform = 3;
    rotated.scale = 1.25;
    auto mirroring = home(2, "DP-3", {0, 0});
    mirroring.mirrorOf = "DP-4";
    const std::vector<SCase> cases{
        {"home", {off, home(1, "DP-4", {2560, 0}), home(2, "DP-3", {0, 0})}},
        {"desk", {embedded(), unknown("DP-1", {1920, 0})}},
        {"rotated", {rotated, home(2, "DP-3", {1152, 0})}},
        {"mirror", {mirroring, home(1, "DP-4", {0, 0})}},
        {"side", {embedded({2560, 0}), home(1, "DP-4", {0, 0})}},
    };
    for (const auto &k : cases) {
        const auto c = run(k.name, k.outputs);
        const auto parsed = paste(c);
        EXPECT_TRUE(parsed.errors.empty()) << k.name << ": " << parsed.errors.front();
        const auto s =
            selectProfile(identities(k.outputs), parsed.outputs, parsed.profiles, SDefaultsConfig{});
        EXPECT_EQ(s.profile, k.name) << text(c);
        EXPECT_EQ(s.kind, eMatchKind::Exact) << k.name;
        for (const auto &o : k.outputs) {
            const auto &p = plan(s, o.identity.connector);
            EXPECT_EQ(p.enabled, o.enabled) << k.name << " " << o.identity.connector;
            if (!o.enabled)
                continue;
            EXPECT_EQ(p.mirrorOf, o.mirrorOf) << k.name << " " << o.identity.connector;
            if (!o.mirrorOf) {
                EXPECT_EQ(p.position, o.position) << k.name << " " << o.identity.connector;
            }
            EXPECT_DOUBLE_EQ(p.scale, o.scale) << k.name << " " << o.identity.connector;
            EXPECT_EQ(p.transform, o.transform) << k.name << " " << o.identity.connector;
        }
        // Slots from left to right.
        std::vector<int> xs;
        for (const auto &connector : s.slotConnectors())
            xs.push_back(std::ranges::find(k.outputs, connector,
                                           [](const auto &o) { return o.identity.connector; })
                             ->position.x);
        EXPECT_TRUE(std::ranges::is_sorted(xs)) << k.name;
    }
}
