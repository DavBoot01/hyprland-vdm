#include "core/Layout.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using VDM::CLayout;

TEST(Layout, CreatesDesktopsNumberedFromOne) {
    CLayout layout(3);
    ASSERT_EQ(layout.getVirtualDesktopCount(), 3);
    EXPECT_EQ(layout.getVirtualDesktops().front().getID(), 1);
    EXPECT_EQ(layout.getVirtualDesktops().back().getID(), 3);
    EXPECT_EQ(layout.getVirtualDesktopById(4), nullptr);
}

TEST(Layout, NegativeCountMeansEmpty) {
    CLayout layout(-2);
    EXPECT_EQ(layout.getVirtualDesktopCount(), 0);
    EXPECT_TRUE(layout.getVirtualDesktops().empty());
}

TEST(Layout, OnlyOneDesktopIsActive) {
    CLayout layout(3);
    layout.setActiveVirtualDesktop(2);
    for (const auto &vd : layout.getVirtualDesktops())
        EXPECT_EQ(vd.isActive(), vd.getID() == 2);
}

TEST(Layout, DetailedJsonListsBindings) {
    CLayout layout(1);
    layout.getVirtualDesktopById(1)->bindWorkspace(7, 101);
    layout.getVirtualDesktopById(1)->bindWorkspace(3, 1);
    const auto j = nlohmann::json::parse(layout.toStringDetailed(true));
    const auto &bindings = j.at("virtualDesktops").at(0).at("bindings");
    ASSERT_EQ(bindings.size(), 2U);
    EXPECT_EQ(bindings[0].at("monitorId"), 3); // sorted by monitor id
    EXPECT_EQ(bindings[1].at("workspaceId"), 101);
}
