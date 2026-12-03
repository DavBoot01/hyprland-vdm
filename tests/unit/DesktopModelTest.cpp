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

TEST(DesktopModelCount, StartsAtMinAndKeepsItsCountAcrossConfigure) {
    SDesktopsConfig config;
    config.min = 2;
    config.max = 6;
    auto m = model({"DP-1", "DP-2"}, config);
    EXPECT_EQ(m.count(), 2);
    m.setCount(5);
    EXPECT_EQ(m.count(), 5);
    m.setActiveDesktop("main", 5);
    m.configure(config);
    EXPECT_EQ(m.count(), 5) << "a reload keeps the number";
    config.max = 4;
    m.configure(config);
    EXPECT_EQ(m.count(), 4) << "clamped down";
    EXPECT_EQ(m.activeDesktop("main"), 4) << "the group moves to the last desktop";
    config.min = 6;
    config.max = 8;
    m.configure(config);
    EXPECT_EQ(m.count(), 6) << "clamped up";
    m.setCount(20);
    EXPECT_EQ(m.count(), 8);
    m.setCount(0);
    EXPECT_EQ(m.count(), 6);
}

TEST(DesktopModelCount, ManagedUpToCountReservedUpToMax) {
    SDesktopsConfig config;
    config.min = 2;
    config.max = 5;
    auto m = model({"DP-1", "DP-2"}, config);
    EXPECT_EQ(m.workspacesOf(m.slots()[1]), (std::vector<Scheme::WorkspaceId>{101, 102}));
    EXPECT_TRUE(m.locate(102));
    EXPECT_FALSE(m.locate(103)) << "not a desktop yet";
    ASSERT_TRUE(m.locateReserved(103));
    EXPECT_EQ(m.locateReserved(105)->desktop, 5);
    EXPECT_FALSE(m.locateReserved(106));
    EXPECT_EQ(m.reservedRanges().front(), (SLaneRange{0, 1, 5}));
    EXPECT_FALSE(m.targetDesktop("main", SDesktopTarget::desktop(3)));
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::prev()), 2) << "wraps on count";
    EXPECT_FALSE(m.rename(3, "x"));
}

TEST(DesktopModelCount, StartsFromTheDesktopsInUse) {
    SDesktopsConfig config;
    config.min = 2;
    config.max = 6;
    const auto m = model({"DP-1", "DP-2"}, config);
    EXPECT_EQ(m.startingCount({}), 2);
    EXPECT_EQ(m.startingCount({1, 104}), 4) << "a window on desktop 4 of lane 1";
    EXPECT_EQ(m.startingCount({9, 7, 2000}), 2) << "beyond max or outside the lanes";
    EXPECT_EQ(m.startingCount({6}), 6);
}

namespace {

CDesktopModel variable(int min, int max, std::vector<std::string> names = {}) {
    SDesktopsConfig config;
    config.min = min;
    config.max = max;
    config.names = std::move(names);
    return model({"DP-1", "DP-2"}, config);
}

std::vector<std::string> names(const CDesktopModel &m) {
    std::vector<std::string> out;
    for (int d = 1; d <= m.count(); ++d)
        out.push_back(m.desktopName(d));
    return out;
}

} // namespace

TEST(DesktopModelCreate, NamesAndLimits) {
    auto m = variable(2, 4, {"Main", "Web", "Code"});
    EXPECT_EQ(*m.checkCreate(std::nullopt), "Code");
    m.create(std::nullopt);
    EXPECT_EQ(names(m), (std::vector<std::string>{"Main", "Web", "Code"}));
    EXPECT_FALSE(m.checkCreate("Web")) << "a name in use";
    EXPECT_EQ(*m.checkCreate(std::nullopt), "4");
    m.create("Notes");
    EXPECT_EQ(m.count(), 4);
    EXPECT_EQ(m.desktopName(4), "Notes");
    const auto full = m.checkCreate(std::nullopt);
    ASSERT_FALSE(full);
    EXPECT_EQ(full.error().code, eErrorCode::NotApplicable);
}

TEST(DesktopModelCreate, ConfiguredNameTakenAfterRenumbering) {
    auto m = variable(1, 5, {"Main", "Web", "Code"});
    m.setCount(3);
    m.destroy(*m.planDestroy(2)); // Main, Code
    EXPECT_EQ(names(m), (std::vector<std::string>{"Main", "Code"}));
    EXPECT_EQ(*m.checkCreate(std::nullopt), "3") << "Code is already desktop 2";
    m.create(std::nullopt);
    EXPECT_EQ(names(m), (std::vector<std::string>{"Main", "Code", "3"}));
}

TEST(DesktopModelDestroy, PlanMovesEveryLane) {
    auto m = variable(1, 6);
    m.setCount(4);
    m.setActiveDesktop("main", 3);
    const auto plan = m.planDestroy(2);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->moves, (std::vector<SWorkspaceMove>{
                               {2, 1}, {3, 2}, {4, 3}, {102, 101}, {103, 102}, {104, 103}}));
    EXPECT_EQ(plan->released, (std::vector<Scheme::WorkspaceId>{4, 104}));
    ASSERT_EQ(plan->groups.size(), 1U);
    EXPECT_EQ(plan->groups[0], (SDestroyPlan::SGroupChange{"main", 3, 2}));

    const auto first = m.planDestroy(1);
    EXPECT_EQ(first->moves.front(), (SWorkspaceMove{2, 1})) << "desktop 2 joins desktop 1";
    EXPECT_EQ(first->moves.size(), 6U);
    const auto last = m.planDestroy(4);
    EXPECT_EQ(last->moves, (std::vector<SWorkspaceMove>{{4, 3}, {104, 103}}));
    EXPECT_TRUE(last->groups.empty()) << "group main on 3 is not renumbered";

    EXPECT_EQ(m.planDestroy(5).error().code, eErrorCode::NotFound);
    m.setCount(1);
    EXPECT_EQ(m.planDestroy(1).error().code, eErrorCode::NotApplicable);
}

TEST(DesktopModelDestroy, ActiveDesktopsAndNamesFollowTheWindows) {
    auto m = variable(1, 9, {"Main", "Web", "Code"});
    m.setCount(5);
    m.rename(4, "Chat");
    m.setActiveDesktop("main", 2);
    const auto plan = m.planDestroy(2);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->groups.front(), (SDestroyPlan::SGroupChange{"main", 2, 1}));
    m.destroy(*plan);
    EXPECT_EQ(m.count(), 4);
    EXPECT_EQ(m.activeDesktop("main"), 1);
    EXPECT_EQ(names(m), (std::vector<std::string>{"Main", "Code", "Chat", "4"}))
        << "desktop 5 had no name: it is named by its new number";
    m.configure(m.config());
    EXPECT_EQ(names(m), (std::vector<std::string>{"Main", "Web", "Code", "4"}))
        << "a reload names by position again";
}

TEST(DesktopModelDestroy, StaticSlotsAreNotRenumbered) {
    SDesktopsConfig config;
    config.min = 1;
    config.max = 5;
    CDesktopModel m;
    m.configure(config);
    m.setSlots({{.connector = "A"}, {.connector = "B", .isStatic = true}});
    m.setCount(3);
    const auto plan = m.planDestroy(3);
    EXPECT_EQ(plan->moves, (std::vector<SWorkspaceMove>{{3, 2}}));
}

namespace {

CDesktopModel dynamicModel(int min, int max, int spare, int count) {
    SDesktopsConfig config;
    config.min = min;
    config.max = max;
    config.dynamic = SDynamicConfig{.spare = spare};
    auto m = model({"DP-1"}, config);
    m.setCount(count);
    return m;
}

} // namespace

TEST(DesktopModelSpare, GrowsToKeepEmptyDesktopsAtTheEnd) {
    const auto m = dynamicModel(1, 5, 1, 2);
    EXPECT_EQ(m.evaluateSpare({false, false}, {1}), (SSpareDecision{.add = 1}));
    EXPECT_EQ(m.evaluateSpare({false, true}, {1}), SSpareDecision{});
    EXPECT_EQ(m.evaluateSpare({true, false}, {2}), (SSpareDecision{.add = 1}))
        << "an empty desktop in the middle does not count";
    const auto two = dynamicModel(1, 5, 2, 4);
    EXPECT_EQ(two.evaluateSpare({false, false, false, false}, {}), (SSpareDecision{.add = 1}))
        << "capped by max";
}

TEST(DesktopModelSpare, ShrinksButNeverAShownDesktopNorBelowMin) {
    const auto m = dynamicModel(2, 6, 1, 5);
    EXPECT_EQ(m.evaluateSpare({false, true, true, true, true}, {1}), (SSpareDecision{.remove = 3}));
    EXPECT_EQ(m.evaluateSpare({false, true, true, true, true}, {4}), (SSpareDecision{.remove = 1}))
        << "stops at the shown desktop";
    EXPECT_EQ(m.evaluateSpare({true, true, true, true, true}, {}), (SSpareDecision{.remove = 3}))
        << "not below min";
    EXPECT_EQ(m.evaluateSpare({false, true, false, true, true}, {}), (SSpareDecision{.remove = 1}))
        << "the empty desktop in the middle stays";
}

TEST(DesktopModelSpare, NothingWithoutDynamic) {
    auto m = variable(1, 5);
    m.setCount(3);
    EXPECT_EQ(m.evaluateSpare({false, false, false}, {}), SSpareDecision{});
    EXPECT_FALSE(m.spareWouldUndo(3, {false, false, true}));
}

TEST(DesktopModelSpare, DestroyThatSpareWouldUndo) {
    const auto m = dynamicModel(1, 6, 1, 4);
    EXPECT_TRUE(m.spareWouldUndo(4, {false, false, false, true}));
    EXPECT_FALSE(m.spareWouldUndo(3, {false, false, false, true}));
    EXPECT_FALSE(m.spareWouldUndo(4, {false, false, true, true}))
        << "two empty at the end: one may go";
    EXPECT_FALSE(m.spareWouldUndo(2, {false, true, false, true})) << "in the middle";
}

// ── previous desktop (M6) ───────────────────────────────────────────────────

TEST(DesktopModelPrevious, EveryChangeRemembersTheDesktopBefore) {
    auto m = model({"DP-1"});
    EXPECT_FALSE(m.previousDesktop("main"));
    m.setActiveDesktop("main", 1); // the first desktop of a group is not a change
    EXPECT_FALSE(m.previousDesktop("main"));
    m.setActiveDesktop("main", 3);
    EXPECT_EQ(m.previousDesktop("main"), 1);
    m.setActiveDesktop("main", 3); // the same desktop changes nothing
    EXPECT_EQ(m.previousDesktop("main"), 1);
    m.setActiveDesktop("main", 2);
    EXPECT_EQ(m.previousDesktop("main"), 3);
    m.setActiveDesktop("main", 9); // out of range: ignored
    EXPECT_EQ(m.previousDesktop("main"), 3);
}

TEST(DesktopModelPrevious, LastGoesBackAndForth) {
    auto m = model({"DP-1"});
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::last()), 1); // none: where it is
    m.setActiveDesktop("main", 1);
    m.setActiveDesktop("main", 4);
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::last()), 1);
    m.setActiveDesktop("main", 1);
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::last()), 4);
}

TEST(DesktopModelPrevious, BackAndForthOnlyWhenConfiguredAndExplicit) {
    SDesktopsConfig config;
    auto m = model({"DP-1"}, config);
    m.setActiveDesktop("main", 1);
    m.setActiveDesktop("main", 3);
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::desktop(3), true), 3); // off
    config.backAndForth = true;
    m.configure(config);
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::desktop(3), true), 1);
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::desktop(3), false), 3); // a follow
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::desktop(2), true), 2);
    EXPECT_EQ(*m.targetDesktop("main", SDesktopTarget::next(), true), 4);
}

TEST(DesktopModelPrevious, FollowsRenumbering) {
    auto m = variable(1, 9);
    m.setCount(6);
    m.setActiveDesktop("main", 5);
    m.setActiveDesktop("main", 2);
    m.destroy(*m.planDestroy(3)); // previous 5 → 4
    EXPECT_EQ(m.activeDesktop("main"), 2);
    EXPECT_EQ(m.previousDesktop("main"), 4);
    m.destroy(*m.planDestroy(4)); // the previous desktop destroyed: its windows went to 3
    EXPECT_EQ(m.previousDesktop("main"), 3);
    m.destroy(*m.planDestroy(3)); // now it would be the active desktop: gone
    EXPECT_EQ(m.activeDesktop("main"), 2);
    EXPECT_FALSE(m.previousDesktop("main"));
}

TEST(DesktopModelPrevious, ClearedWhenItsDesktopIsRemovedAtTheEnd) {
    auto m = variable(1, 9);
    m.setCount(5);
    m.setActiveDesktop("main", 5);
    m.setActiveDesktop("main", 1);
    m.setCount(4); // spare, or a reload with a lower max
    EXPECT_FALSE(m.previousDesktop("main"));
}

TEST(DesktopModelSession, RestoresPreviousDesktop) {
    auto m = variable(1, 9);
    m.setCount(5);
    m.setActiveDesktop("main", 3);
    m.setPreviousDesktop("main", 4);
    EXPECT_EQ(m.previousDesktop("main"), 4);
    m.setPreviousDesktop("main", 3); // the active one
    EXPECT_FALSE(m.previousDesktop("main"));
    m.setPreviousDesktop("main", 8); // does not exist
    EXPECT_FALSE(m.previousDesktop("main"));
}

TEST(DesktopModelSession, RestoresRuntimeNames) {
    auto m = variable(3, 9, {"Main", "Web"});
    m.setCount(4);
    m.restoreRuntimeNames({{2, "Mail"}, {3, "Main"}, {4, ""}, {7, "Far"}});
    EXPECT_EQ(m.desktopName(2), "Mail");
    EXPECT_EQ(m.desktopName(3), "3") << "Main is desktop 1's name";
    EXPECT_EQ(m.desktopName(4), "4");
    EXPECT_EQ(m.runtimeNames().count(7), 0u);
}
