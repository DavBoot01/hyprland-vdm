#include "core/Selection.hpp"

#include <algorithm>
#include <gtest/gtest.h>

using namespace VDM;

namespace {

SOutputDecl decl(std::string name, std::optional<std::string> model,
                 std::optional<std::string> serial, std::string mode = "preferred") {
    SOutputDecl d;
    d.name = std::move(name);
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

SProfileEntry off(std::string output) {
    auto e = at(std::move(output));
    e.disabled = true;
    return e;
}

SExtraPolicy mirror(std::string of) {
    SExtraPolicy p;
    p.action = "mirror";
    p.mirrorOf = std::move(of);
    return p;
}

// The kanshi configuration of configuration.md.
std::vector<SOutputDecl> outputs() {
    SOutputDecl embedded;
    embedded.name = "embedded";
    embedded.connector = "eDP-1";
    embedded.mode = "1920x1080@60.05";
    embedded.scale = 1;
    return {embedded,
            decl("home_1", "MSI MD271QP", "PA4H351900031", "2560x1440@59.95"),
            decl("home_2", "MSI MD271QP", "PA4H351700135", "2560x1440@59.95"),
            decl("work_1", "U27B3M", "17ZQ9HA009275", "3840x2160@30"),
            decl("work_2", "U27V4G6B", "QABM3HA002578", "3840x2160@59.997"),
            decl("meeting_437", "65BDL3000Q", std::nullopt, "1920x1080@60"),
            decl("portable", "A05-P156AT1", std::nullopt, "1920x1080@60")};
}

std::vector<SProfileDecl> profiles() {
    auto embeddedStatic = at("embedded", SPosition{7680, 0});
    embeddedStatic.isStatic = true;
    return {
        {"home_extended",
         {at("home_1", SPosition{0, 0}), at("home_2", SPosition{2560, 0}),
          at("portable", SPosition{5120, 0}), off("embedded")},
         std::nullopt},
        {"work",
         {at("work_1", SPosition{0, 0}), at("work_2", SPosition{3840, 0}), embeddedStatic},
         std::nullopt},
        {"home",
         {at("home_1", SPosition{0, 0}), at("home_2", SPosition{2560, 0}), off("embedded")},
         mirror("home_1")},
        {"home_portable",
         {at("embedded", SPosition{0, 0}), at("portable", SPosition{1920, 0})},
         std::nullopt},
        {"work2",
         {at("embedded", SPosition{0, 0}), at("work_2", SPosition{1920, 0})},
         std::nullopt},
        {"meetingroom_437",
         {at("embedded", SPosition{0, 0}), at("meeting_437", SPosition{1920, 0})},
         mirror("embedded")},
        {"alone", {at("embedded", SPosition{0, 0})}, std::nullopt},
    };
}

// Displays by declaration name, with plausible connectors; "?" is an unknown display.
SConnectedOutput display(const std::string &what, const std::string &connector) {
    if (what == "embedded")
        return {connector, "AU Optronics", "0x559C", "", 1920, 1080};
    if (what == "home_1")
        return {connector, "Microstep", "MSI MD271QP", "PA4H351900031", 2560, 1440};
    if (what == "home_2")
        return {connector, "Microstep", "MSI MD271QP", "PA4H351700135", 2560, 1440};
    if (what == "work_2")
        return {connector, "AOC", "U27V4G6B", "QABM3HA002578", 3840, 2160};
    if (what == "meeting_437")
        return {connector, "Philips", "65BDL3000Q", "", 1920, 1080};
    if (what == "portable")
        return {connector, "?", "A05-P156AT1", "", 1920, 1080};
    return {connector, "Unknown", "Display", "", 1280, 1024};
}

SSelection select(std::vector<SConnectedOutput> connected, SDefaultsConfig defaults = {}) {
    return selectProfile(connected, outputs(), profiles(), defaults);
}

const SOutputPlan &plan(const SSelection &s, std::string_view connector) {
    const auto it = std::ranges::find(s.outputs, connector, &SOutputPlan::connector);
    EXPECT_NE(it, s.outputs.end()) << connector;
    return *it;
}

} // namespace

// The table of design.md "Choosing a profile".
TEST(Selection, EmbeddedAloneIsExact) {
    const auto s = select({display("embedded", "eDP-1")});
    EXPECT_EQ(s.profile, "alone");
    EXPECT_EQ(s.kind, eMatchKind::Exact);
}

TEST(Selection, HomeIsExact) {
    const auto s = select(
        {display("embedded", "eDP-1"), display("home_1", "DP-4"), display("home_2", "DP-3")});
    EXPECT_EQ(s.profile, "home");
    EXPECT_EQ(s.kind, eMatchKind::Exact);
    EXPECT_FALSE(plan(s, "eDP-1").enabled);
    EXPECT_EQ(s.slotConnectors(), (std::vector<std::string>{"DP-4", "DP-3"}));
}

TEST(Selection, HomeExtendedIsExact) {
    const auto s = select({display("embedded", "eDP-1"), display("home_1", "DP-4"),
                           display("home_2", "DP-3"), display("portable", "DP-5")});
    EXPECT_EQ(s.profile, "home_extended");
    EXPECT_EQ(s.kind, eMatchKind::Exact);
    EXPECT_EQ(plan(s, "DP-5").position, (SPosition{5120, 0}));
}

TEST(Selection, HomeWithAGuestMirrorsHome1) {
    const auto s = select({display("embedded", "eDP-1"), display("home_1", "DP-4"),
                           display("home_2", "DP-3"), display("?", "HDMI-A-1")});
    EXPECT_EQ(s.profile, "home");
    EXPECT_EQ(s.kind, eMatchKind::Partial);
    EXPECT_TRUE(plan(s, "HDMI-A-1").extra);
    EXPECT_EQ(plan(s, "HDMI-A-1").mirrorOf, "DP-4");
}

TEST(Selection, MeetingRoomProjectorMirrorsThePanel) {
    const auto s = select(
        {display("embedded", "eDP-1"), display("meeting_437", "HDMI-A-1"), display("?", "DP-2")});
    EXPECT_EQ(s.profile, "meetingroom_437");
    EXPECT_EQ(s.kind, eMatchKind::Partial);
    EXPECT_EQ(plan(s, "DP-2").mirrorOf, "eDP-1");
}

TEST(Selection, UnknownDisplayExtendsAlone) {
    const auto s = select({display("embedded", "eDP-1"), display("?", "HDMI-A-1")});
    EXPECT_EQ(s.profile, "alone");
    EXPECT_EQ(s.kind, eMatchKind::Partial);
    EXPECT_EQ(plan(s, "HDMI-A-1").position, (SPosition{1920, 0}));
    EXPECT_EQ(plan(s, "HDMI-A-1").mode, "preferred"); // policy mode for unknown displays
    EXPECT_EQ(s.slotConnectors(), (std::vector<std::string>{"eDP-1", "HDMI-A-1"}));
}

TEST(Selection, KnownExtraKeepsItsOwnSettings) {
    const auto s = select(
        {display("embedded", "eDP-1"), display("home_1", "DP-4"), display("work_2", "DP-6")});
    EXPECT_EQ(s.profile, "work2"); // two outputs beat alone's one
    EXPECT_EQ(s.kind, eMatchKind::Partial);
    const auto &home1 = plan(s, "DP-4");
    EXPECT_TRUE(home1.extra);
    EXPECT_EQ(home1.mode, "2560x1440@59.95");
    EXPECT_EQ(home1.position, (SPosition{1920 + 3840, 0}));
}

TEST(Selection, MissingOutputExcludesAProfile) {
    const auto s = select({display("embedded", "eDP-1"), display("home_1", "DP-4")});
    EXPECT_EQ(s.profile, "alone"); // home needs home_2
    EXPECT_EQ(s.kind, eMatchKind::Partial);
    EXPECT_EQ(plan(s, "DP-4").position, (SPosition{1920, 0}));
}

TEST(Selection, UnknownOnlyIsFallbackAtOrigin) {
    const auto s = select({display("?", "DP-1")});
    EXPECT_FALSE(s.profile);
    EXPECT_EQ(s.kind, eMatchKind::Fallback);
    EXPECT_EQ(plan(s, "DP-1").position, (SPosition{0, 0}));
}

TEST(Selection, TwoUnknownExtendInConnectorOrder) {
    const auto s = select({display("?", "DP-10"), display("?", "DP-2")});
    EXPECT_EQ(s.kind, eMatchKind::Fallback);
    EXPECT_EQ(plan(s, "DP-2").position, (SPosition{0, 0}));
    EXPECT_EQ(plan(s, "DP-10").position, (SPosition{1280, 0}));
    EXPECT_EQ(s.slotConnectors(), (std::vector<std::string>{"DP-2", "DP-10"}));
}

TEST(Selection, Deterministic) {
    const std::vector<SConnectedOutput> c{display("embedded", "eDP-1"), display("?", "HDMI-A-1")};
    const auto a = select(c), b = select(c);
    EXPECT_EQ(a.profile, b.profile);
    EXPECT_EQ(a.slotConnectors(), b.slotConnectors());
}

TEST(Selection, StaticEntryHasNoGroup) {
    const auto s = selectProfile({display("embedded", "eDP-1"),
                                  display("work_2", "DP-6"),
                                  {"DP-5", "AOC", "U27B3M", "17ZQ9HA009275", 3840, 2160}},
                                 outputs(), profiles(), {});
    EXPECT_EQ(s.profile, "work");
    EXPECT_TRUE(plan(s, "eDP-1").isStatic);
    EXPECT_TRUE(plan(s, "eDP-1").group.empty());
    EXPECT_EQ(plan(s, "DP-5").group, "main");
}

TEST(Extras, PlacementSides) {
    for (const auto &[side, expected] :
         std::vector<std::pair<std::string, SPosition>>{{"right", {1920, 0}},
                                                        {"left", {-1280, 0}},
                                                        {"above", {0, -1024}},
                                                        {"below", {0, 1080}}}) {
        SDefaultsConfig defaults;
        defaults.extra.placement = side;
        const auto s = select({display("embedded", "eDP-1"), display("?", "DP-1")}, defaults);
        EXPECT_EQ(plan(s, "DP-1").position, expected) << side;
    }
}

TEST(Extras, SeveralExtrasDoNotOverlap) {
    const auto s =
        select({display("embedded", "eDP-1"), display("?", "DP-2"), display("?", "DP-1")});
    EXPECT_EQ(plan(s, "DP-1").position, (SPosition{1920, 0}));
    EXPECT_EQ(plan(s, "DP-2").position, (SPosition{1920 + 1280, 0}));
}

TEST(Extras, DisableAndUnknownScale) {
    SDefaultsConfig defaults;
    defaults.extra.action = "disable";
    const auto s = select({display("embedded", "eDP-1"), display("?", "DP-1")}, defaults);
    EXPECT_FALSE(plan(s, "DP-1").enabled);
    EXPECT_EQ(s.slotConnectors(), (std::vector<std::string>{"eDP-1"}));

    SDefaultsConfig scaled;
    scaled.extra.scale = 2;
    scaled.extra.mode = "2560x1440";
    const auto t =
        select({display("embedded", "eDP-1"), display("?", "DP-1"), display("?", "DP-2")}, scaled);
    EXPECT_EQ(plan(t, "DP-1").scale, 2);
    EXPECT_EQ(plan(t, "DP-2").position, (SPosition{1920 + 1280, 0})); // 2560 / 2
}

TEST(Extras, NeverEveryDisplayOff) {
    SDefaultsConfig defaults;
    defaults.extra.action = "disable";
    const auto s = select({display("?", "DP-2"), display("?", "DP-1")}, defaults);
    EXPECT_TRUE(plan(s, "DP-1").enabled);
    EXPECT_FALSE(plan(s, "DP-2").enabled);
    EXPECT_EQ(s.warnings.size(), 1U);
}

TEST(Extras, AutoPositionsFollowThePreviousEntries) {
    std::vector<SProfileDecl> p{{"auto", {at("home_1"), at("home_2")}, std::nullopt}};
    const auto s =
        selectProfile({display("home_1", "DP-4"), display("home_2", "DP-3")}, outputs(), p, {});
    EXPECT_EQ(plan(s, "DP-4").position, (SPosition{0, 0}));
    EXPECT_EQ(plan(s, "DP-3").position, (SPosition{2560, 0}));
}

TEST(Forced, UsedWhenApplicable) {
    const std::vector<SConnectedOutput> c{display("embedded", "eDP-1"), display("home_1", "DP-4"),
                                          display("home_2", "DP-3")};
    const auto s = selectProfile(c, outputs(), profiles(), {}, std::string("alone"));
    EXPECT_EQ(s.profile, "alone");
    EXPECT_TRUE(s.forced);
    EXPECT_EQ(s.kind, eMatchKind::Partial);

    const auto t = selectProfile(c, outputs(), profiles(), {}, std::string("work"));
    EXPECT_EQ(t.profile, "home"); // work not applicable: automatic
    EXPECT_FALSE(t.forced);
    EXPECT_FALSE(t.warnings.empty());
}

TEST(LogicalSize, ScaleAndTransform) {
    const SConnectedOutput o{"DP-1", "", "", "", 3840, 2160};
    EXPECT_EQ(logicalSize(o, "preferred", 2, 0).w, 1920);
    EXPECT_EQ(logicalSize(o, "1920x1080@60", 0, 0).w, 1920);
    EXPECT_EQ(logicalSize(o, "preferred", 1, 1).w, 2160); // rotated
}

TEST(Selection, ApplicableProfilesNeedEveryOutputConnected) {
    const auto names = applicableProfiles(
        {display("embedded", "eDP-1"), display("home_1", "DP-4"), display("home_2", "DP-3")},
        outputs(), profiles());
    EXPECT_EQ(names, (std::vector<std::string>{"home", "alone"}));
    EXPECT_TRUE(applicableProfiles({}, outputs(), profiles()).empty());
}

// ── lid (M6) ────────────────────────────────────────────────────────────────

namespace {

std::vector<SOutputDecl> withLid() {
    auto o = outputs();
    o.front().lid = true; // embedded
    return o;
}

SSelection closed(std::vector<SConnectedOutput> connected) {
    return selectProfile(connected, withLid(), profiles(), {}, std::nullopt, true);
}

} // namespace

TEST(SelectionLid, WorkWithoutThePanelIsExact) {
    const auto s = closed({display("embedded", "eDP-1"), display("work_2", "DP-3"),
                           {"DP-4", "AOC", "U27B3M", "17ZQ9HA009275", 3840, 2160}});
    EXPECT_EQ(s.profile, "work");
    EXPECT_EQ(s.kind, eMatchKind::Exact);
    EXPECT_EQ(s.slotConnectors(), (std::vector<std::string>{"DP-4", "DP-3"}));
    EXPECT_FALSE(plan(s, "eDP-1").enabled);
    EXPECT_EQ(s.lidOff, "eDP-1");
}

TEST(SelectionLid, HomeStaysHomeAndPortableAloneLosesThePanel) {
    const auto home = closed(
        {display("embedded", "eDP-1"), display("home_1", "DP-4"), display("home_2", "DP-3")});
    EXPECT_EQ(home.profile, "home");
    EXPECT_EQ(home.kind, eMatchKind::Exact);
    EXPECT_EQ(home.slotConnectors(), (std::vector<std::string>{"DP-4", "DP-3"}));
    const auto portable = closed({display("embedded", "eDP-1"), display("portable", "DP-5")});
    EXPECT_EQ(portable.profile, "home_portable"); // first declared with just portable
    EXPECT_EQ(portable.kind, eMatchKind::Exact);
    EXPECT_EQ(portable.slotConnectors(), (std::vector<std::string>{"DP-5"}));
}

TEST(SelectionLid, ThePanelAloneStaysOn) {
    const auto s = closed({display("embedded", "eDP-1")});
    EXPECT_EQ(s.profile, "alone");
    EXPECT_TRUE(plan(s, "eDP-1").enabled);
    EXPECT_FALSE(s.lidOff);
}

TEST(SelectionLid, WithoutALidDeclarationNothingChanges) {
    const auto s = selectProfile({display("embedded", "eDP-1"), display("portable", "DP-5")},
                                 outputs(), profiles(), {}, std::nullopt, true);
    EXPECT_EQ(s.profile, "home_portable");
    EXPECT_TRUE(plan(s, "eDP-1").enabled);
    EXPECT_FALSE(s.lidOff);
}

TEST(SelectionLid, ReductionDropsEmptyProfilesAndMirrorsOfThePanel) {
    auto profs = profiles();
    auto mirrored = at("meeting_437");
    mirrored.mirrorOf = "embedded";
    profs.push_back({"mirror", {at("embedded"), mirrored}, std::nullopt});
    const auto r = reduceForClosedLid({display("embedded", "eDP-1"), display("meeting_437", "HDMI-A-1")},
                                      withLid(), profs);
    EXPECT_EQ(r.connector, "eDP-1");
    EXPECT_EQ(r.declaration, "embedded");
    ASSERT_EQ(r.connected.size(), 1U);
    EXPECT_TRUE(std::ranges::none_of(r.profiles, [](const auto &p) { return p.name == "alone"; }));
    const auto m = std::ranges::find(r.profiles, "mirror", &SProfileDecl::name);
    ASSERT_NE(m, r.profiles.end());
    ASSERT_EQ(m->outputs.size(), 1U);
    EXPECT_FALSE(m->outputs.front().mirrorOf);
    EXPECT_EQ(applicableProfiles({display("embedded", "eDP-1"), display("meeting_437", "HDMI-A-1")},
                                 withLid(), profiles(), true),
              (std::vector<std::string>{"meetingroom_437"}));
}
