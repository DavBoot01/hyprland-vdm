#include "core/Sticky.hpp"

#include <gtest/gtest.h>

using namespace VDM;

namespace {

/** @brief eDP-1 (slot 0, main), DP-2 (slot 1, main), DP-3 (slot 2, work), DP-4 static. */
CDesktopModel model() {
    CDesktopModel m;
    m.configure({});
    m.setSlots({{.connector = "eDP-1"},
                {.connector = "DP-2"},
                {.connector = "DP-3", .group = "work"},
                {.connector = "DP-4", .isStatic = true}});
    return m;
}

} // namespace

TEST(Sticky, FloatingWindowsArePinnedOthersMoved) {
    EXPECT_EQ(stickyHow(true, false), eStickyHow::Pin);
    EXPECT_EQ(stickyHow(false, false), eStickyHow::Move);
    EXPECT_EQ(stickyHow(true, true), eStickyHow::Move);
    EXPECT_EQ(stickyHow(false, true), eStickyHow::Move);
}

TEST(Sticky, Actions) {
    EXPECT_TRUE(applyStickyAction("on", false));
    EXPECT_TRUE(applyStickyAction("on", true));
    EXPECT_FALSE(applyStickyAction("off", true));
    EXPECT_FALSE(applyStickyAction("off", false));
    EXPECT_TRUE(applyStickyAction("toggle", false));
    EXPECT_FALSE(applyStickyAction("toggle", true));
}

TEST(Sticky, SwitchChangesTheGroupsManagedSlots) {
    const auto m = model();
    const auto *edp = m.slotForConnector("eDP-1"), *dp2 = m.slotForConnector("DP-2");
    ASSERT_TRUE(edp && dp2);
    const auto changes = switchChanges(m, "main", 1, 3);
    const std::map<Scheme::WorkspaceId, Scheme::WorkspaceId> expected = {
        {m.workspaceId(1, *edp), m.workspaceId(3, *edp)},
        {m.workspaceId(1, *dp2), m.workspaceId(3, *dp2)}};
    EXPECT_EQ(changes, expected);
    EXPECT_EQ(switchChanges(m, "work", 2, 1).size(), 1u);
    EXPECT_TRUE(switchChanges(m, "main", 2, 2).empty());
    EXPECT_TRUE(switchChanges(m, "nobody", 1, 2).empty());
}

TEST(Sticky, NativeChangesOnlyBetweenDesktopsOfOneLane) {
    const auto m = model();
    const auto *edp = m.slotForConnector("eDP-1"), *dp2 = m.slotForConnector("DP-2");
    ASSERT_TRUE(edp && dp2);
    const auto from = m.workspaceId(1, *edp), to = m.workspaceId(4, *edp);
    EXPECT_EQ(nativeChange(m, from, to), (std::pair{from, to}));
    EXPECT_FALSE(nativeChange(m, from, from));
    EXPECT_FALSE(nativeChange(m, from, m.workspaceId(2, *dp2))); // another lane
    EXPECT_FALSE(nativeChange(m, from, 99));                     // outside the desktops
    EXPECT_FALSE(nativeChange(m, 99, to));
}

TEST(Sticky, OnlyMovedWindowsOnAnOldWorkspaceMove) {
    const std::vector<SStickyWindow> windows = {
        {"0xa", 1, eStickyHow::Move},
        {"0xb", 1, eStickyHow::Pin},             // Hyprland moves it
        {"0xc", 2, eStickyHow::Move},            // not on a changed workspace
        {"0xd", std::nullopt, eStickyHow::Move}, // special workspace
        {"0xe", 101, eStickyHow::Move},
    };
    const auto moves = stickyMoves(windows, {{1, 3}, {101, 103}});
    const std::vector<SStickyMove> expected = {{"0xa", 3}, {"0xe", 103}};
    EXPECT_EQ(moves, expected);
    EXPECT_TRUE(stickyMoves(windows, {}).empty());
}
