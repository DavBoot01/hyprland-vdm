#include "core/DesktopModel.hpp"

#include <gtest/gtest.h>

using namespace VDM;

namespace {

CDesktopModel model(std::vector<std::string> outputs, SDesktopsConfig config = {}) {
    CDesktopModel m;
    m.configure(config);
    m.setOutputs(std::move(outputs));
    return m;
}

} // namespace

TEST(NaturalOrder, DigitRunsCompareByValue) {
    EXPECT_TRUE(naturalLess("DP-2", "DP-10"));
    EXPECT_FALSE(naturalLess("DP-10", "DP-2"));
    EXPECT_TRUE(naturalLess("DP-10", "HDMI-A-1"));
    EXPECT_TRUE(naturalLess("HDMI-A-1", "eDP-1")); // byte order: upper case first
    EXPECT_TRUE(naturalLess("WAYLAND-9", "WAYLAND-10"));
    EXPECT_FALSE(naturalLess("DP-1", "DP-1"));
    EXPECT_TRUE(naturalLess("DP", "DP-1"));
}

TEST(DesktopModel, SlotsFollowNaturalConnectorOrder) {
    const auto m = model({"DP-10", "eDP-1", "DP-2"});
    ASSERT_EQ(m.slots().size(), 3U);
    EXPECT_EQ(m.slots()[0].connector, "DP-2");
    EXPECT_EQ(m.slots()[1].connector, "DP-10");
    EXPECT_EQ(m.slots()[2].connector, "eDP-1");
    for (size_t i = 0; i < 3; ++i) {
        EXPECT_EQ(m.slots()[i].index, i);
        EXPECT_EQ(m.slots()[i].lane, static_cast<int>(i));
        EXPECT_EQ(m.slots()[i].group, MAIN_GROUP);
    }
}

TEST(DesktopModel, SlotsBeyondMaxSlotsAreUnmanaged) {
    SDesktopsConfig config;
    config.maxSlots = 2;
    const auto m = model({"A-1", "A-2", "A-3"}, config);
    EXPECT_TRUE(m.slots()[1].managed);
    EXPECT_FALSE(m.slots()[2].managed);
    EXPECT_TRUE(m.slots()[2].group.empty());
    EXPECT_TRUE(m.workspacesOf(m.slots()[2]).empty());
    EXPECT_EQ(m.managedSlots().size(), 2U);
}

TEST(DesktopModel, WorkspaceIdsUseLaneTimesStride) {
    const auto m = model({"A-1", "A-2", "A-3"});
    EXPECT_EQ(m.workspaceId(1, m.slots()[0]), 1);
    EXPECT_EQ(m.workspaceId(5, m.slots()[0]), 5);
    EXPECT_EQ(m.workspaceId(2, m.slots()[1]), 102);
    EXPECT_EQ(m.workspaceId(3, m.slots()[2]), 203);
    EXPECT_EQ(m.workspacesOf(m.slots()[1]),
              (std::vector<Scheme::WorkspaceId>{101, 102, 103, 104, 105}));
}

TEST(DesktopModel, StaticSlotKeepsOnlyItsFirstWorkspace) {
    auto m = model({"A-1"});
    SSlot slot = m.slots()[0];
    slot.isStatic = true;
    slot.group.clear();
    EXPECT_EQ(m.workspaceId(4, slot), 1);
    EXPECT_EQ(m.workspacesOf(slot), (std::vector<Scheme::WorkspaceId>{1}));
}

TEST(DesktopModel, ReservedRangeCoversEverySlotLane) {
    SDesktopsConfig config;
    config.count = 3;
    config.stride = 10;
    config.maxSlots = 3;
    const auto m = model({"A-1"}, config); // lanes are reserved even without outputs
    EXPECT_EQ(m.reservedRanges(), (std::vector<SLaneRange>{{0, 1, 3}, {1, 11, 13}, {2, 21, 23}}));
}

TEST(DesktopModel, LocateInvertsIds) {
    SDesktopsConfig config;
    config.count = 3;
    config.stride = 10;
    config.maxSlots = 2;
    const auto m = model({}, config);
    EXPECT_EQ(m.locate(12), (SWorkspaceLocation{2, 1}));
    EXPECT_EQ(m.locate(3), (SWorkspaceLocation{3, 0}));
    EXPECT_FALSE(m.locate(4));   // beyond count
    EXPECT_FALSE(m.locate(10));  // desktop 0
    EXPECT_FALSE(m.locate(21));  // lane 2 >= max_slots
    EXPECT_FALSE(m.locate(-98)); // special workspace
}

TEST(DesktopModel, NamesFallBackToNumbers) {
    SDesktopsConfig config;
    config.names = {"Main", "Web"};
    const auto m = model({}, config);
    EXPECT_EQ(m.desktopName(1), "Main");
    EXPECT_EQ(m.desktopName(2), "Web");
    EXPECT_EQ(m.desktopName(3), "3");
}

TEST(DesktopModel, WorkspaceNamesFollowTheTemplate) {
    SDesktopsConfig config;
    config.names = {"Main"};
    auto m = model({"A-1", "A-2"}, config);
    EXPECT_EQ(m.workspaceName(1, m.slots()[1]), "Main:1");
    EXPECT_EQ(m.workspaceName(2, m.slots()[0]), "2:0");

    config.nameTemplate = "{index}-{name}@{target} {name}";
    m.configure(config);
    EXPECT_EQ(m.workspaceName(1, m.slots()[1]), "1-Main@1 Main");
}

TEST(DesktopModel, GroupsKeepTheirDesktop) {
    auto m = model({"A-1", "A-2"});
    EXPECT_EQ(m.groups(), (std::vector<std::string>{"main"}));
    EXPECT_EQ(m.activeDesktop("main"), 1);
    m.setActiveDesktop("main", 4);
    m.setOutputs({"A-1"});
    EXPECT_EQ(m.activeDesktop("main"), 4);
    m.setActiveDesktop("main", 9); // out of range: ignored
    EXPECT_EQ(m.activeDesktop("main"), 4);
}

TEST(DesktopModel, ShrinkingCountClampsTheActiveDesktop) {
    auto m = model({"A-1"});
    m.setActiveDesktop("main", 5);
    SDesktopsConfig config;
    config.count = 3;
    m.configure(config);
    EXPECT_EQ(m.activeDesktop("main"), 3);
    EXPECT_EQ(m.slots().size(), 1U); // outputs survive a reconfiguration
}

TEST(DesktopModel, SlotForConnector) {
    const auto m = model({"A-2", "A-1"});
    ASSERT_NE(m.slotForConnector("A-2"), nullptr);
    EXPECT_EQ(m.slotForConnector("A-2")->index, 1U);
    EXPECT_EQ(m.slotForConnector("B-1"), nullptr);
}

TEST(DesktopModelSwitch, TargetGroupPrecedence) {
    auto m = model({"A-1", "A-2"});
    EXPECT_EQ(m.targetGroup("main", "B-9", "A-1").value(), "main"); // group wins
    EXPECT_EQ(m.targetGroup(std::nullopt, "A-2", std::nullopt).value(), "main");
    EXPECT_EQ(m.targetGroup(std::nullopt, std::nullopt, "A-1").value(), "main");
    EXPECT_EQ(m.targetGroup(std::nullopt, std::nullopt, std::nullopt).value(), "main");
}

TEST(DesktopModelSwitch, TargetGroupErrors) {
    SDesktopsConfig config;
    config.maxSlots = 1;
    auto m = model({"A-1", "A-2"}, config);
    EXPECT_EQ(m.targetGroup("side", std::nullopt, std::nullopt).error().code, eErrorCode::NotFound);
    EXPECT_EQ(m.targetGroup(std::nullopt, "B-1", std::nullopt).error().code, eErrorCode::NotFound);
    // A-2 is beyond max_slots: connected but unmanaged
    EXPECT_EQ(m.targetGroup(std::nullopt, "A-2", std::nullopt).error().code,
              eErrorCode::NotApplicable);
    // focused on an unmanaged output: main
    EXPECT_EQ(m.targetGroup(std::nullopt, std::nullopt, "A-2").value(), "main");
}

TEST(DesktopModelSwitch, NextAndPrevWrap) {
    auto m = model({"A-1"});
    m.setActiveDesktop("main", 5);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::next()).value(), 1);
    m.setActiveDesktop("main", 1);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::prev()).value(), 5);
    m.setActiveDesktop("main", 3);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::next()).value(), 4);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::prev()).value(), 2);
}

TEST(DesktopModelSwitch, NextAndPrevStopWithoutWrap) {
    SDesktopsConfig config;
    config.wrap = false;
    auto m = model({"A-1"}, config);
    m.setActiveDesktop("main", 5);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::next()).value(), 5);
    m.setActiveDesktop("main", 1);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::prev()).value(), 1);
}

TEST(DesktopModelSwitch, DesktopNumberMustExist) {
    auto m = model({"A-1"});
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::desktop(2)).value(), 2);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::desktop(0)).error().code,
              eErrorCode::NotFound);
    EXPECT_EQ(m.targetDesktop("main", SDesktopTarget::desktop(6)).error().code,
              eErrorCode::NotFound);
}

TEST(DesktopModelSwitch, SlotsOfGroup) {
    SDesktopsConfig config;
    config.maxSlots = 2;
    auto m = model({"A-1", "A-2", "A-3"}, config);
    const auto slots = m.slotsOfGroup("main");
    ASSERT_EQ(slots.size(), 2U);
    EXPECT_EQ(slots[1]->connector, "A-2");
}

TEST(DesktopModelProfiles, SlotsGroupsAndLanesFromAProfile) {
    CDesktopModel m;
    m.configure({});
    m.setOutputLanes({10});
    m.setSlots({{.connector = "DP-4", .group = "main"},
                {.connector = "DP-3", .group = "side"},
                {.connector = "eDP-1", .isStatic = true},
                {.connector = "HDMI-A-1", .declaration = "tv", .outputLane = 10}});
    ASSERT_EQ(m.slots().size(), 4U);
    EXPECT_EQ(m.slots()[0].lane, 0);
    EXPECT_EQ(m.slots()[1].lane, 1);
    EXPECT_EQ(m.slots()[1].group, "side");
    EXPECT_EQ(m.slots()[2].lane, 2);
    EXPECT_TRUE(m.slots()[2].group.empty()); // static
    EXPECT_EQ(m.workspaceId(4, m.slots()[2]), 201);
    EXPECT_EQ(m.slots()[3].binding, eBinding::Output);
    EXPECT_EQ(m.workspaceId(2, m.slots()[3]), 1002);
    EXPECT_EQ(m.workspaceName(2, m.slots()[3]), "2:tv");
    EXPECT_EQ(m.groups(), (std::vector<std::string>{"main", "side"}));
    EXPECT_EQ(m.locate(1003), (SWorkspaceLocation{3, 10}));
    EXPECT_EQ(m.reservedRanges().back(), (SLaneRange{10, 1001, 1005}));
}

TEST(DesktopModelProfiles, OnlyMaxSlotsSlotBoundSlotsAreManaged) {
    SDesktopsConfig config;
    config.maxSlots = 1;
    CDesktopModel m;
    m.configure(config);
    m.setSlots({{.connector = "A"}, {.connector = "B"}, {.connector = "C", .outputLane = 5}});
    EXPECT_TRUE(m.slots()[0].managed);
    EXPECT_FALSE(m.slots()[1].managed);
    EXPECT_TRUE(m.slots()[2].managed); // output lanes do not count against max_slots
}

TEST(DesktopModelProfiles, ConfigureKeepsProfileSlots) {
    CDesktopModel m;
    m.configure({});
    m.setSlots({{.connector = "DP-9"}, {.connector = "DP-1", .group = "side"}});
    SDesktopsConfig config;
    config.count = 3;
    m.configure(config);
    EXPECT_EQ(m.slots()[0].connector, "DP-9"); // not re-sorted
    EXPECT_EQ(m.slots()[1].group, "side");
}
