#include "core/WorkspaceScheme.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

using namespace VDM::Scheme;

TEST(WorkspaceScheme, IdIsDesktopPlusSlotTimesStride) {
    EXPECT_EQ(workspaceIdFor(1, 0, 100), 1);
    EXPECT_EQ(workspaceIdFor(5, 0, 100), 5);
    EXPECT_EQ(workspaceIdFor(1, 1, 100), 101);
    EXPECT_EQ(workspaceIdFor(3, 2, 100), 203);
}

TEST(WorkspaceScheme, DesktopForWorkspaceInvertsTheMapping) {
    for (size_t slot = 0; slot < 3; ++slot)
        for (int desktop = 1; desktop <= 5; ++desktop)
            EXPECT_EQ(desktopForWorkspace(workspaceIdFor(desktop, slot, 100), slot, 100, 5),
                      desktop);
}

TEST(WorkspaceScheme, DesktopForWorkspaceRejectsUnmanagedIds) {
    EXPECT_FALSE(desktopForWorkspace(6, 0, 100, 5));   // beyond the count
    EXPECT_FALSE(desktopForWorkspace(100, 1, 100, 5)); // below slot 1's range
    EXPECT_FALSE(desktopForWorkspace(101, 0, 100, 5)); // slot 1's id seen from slot 0
    EXPECT_FALSE(desktopForWorkspace(-99, 0, 100, 5)); // special workspaces are negative
}

TEST(WorkspaceScheme, StrideIsRaisedAboveTheDesktopCount) {
    EXPECT_EQ(minStride(5), 6);
    EXPECT_EQ(effectiveStride(5, 100), 100);
    EXPECT_EQ(effectiveStride(5, 3), 6);
    EXPECT_EQ(effectiveStride(5, 0), 6);
    EXPECT_EQ(effectiveStride(5, -10), 6);
}

TEST(WorkspaceScheme, EffectiveStrideNeverCollides) {
    for (int count = 1; count <= 12; ++count) {
        const int stride = effectiveStride(count, 1);
        for (int desktop = 1; desktop <= count; ++desktop)
            EXPECT_LT(workspaceIdFor(desktop, 0, stride), workspaceIdFor(1, 1, stride));
    }
}

TEST(WorkspaceScheme, DesktopCountDefaultsWhenNotPositive) {
    EXPECT_EQ(effectiveDesktopCount(0), DEFAULT_DESKTOP_COUNT);
    EXPECT_EQ(effectiveDesktopCount(-1), DEFAULT_DESKTOP_COUNT);
    EXPECT_EQ(effectiveDesktopCount(9), 9);
}

TEST(WorkspaceScheme, SlotsFollowConnectorNames) {
    struct FakeMonitor {
        std::string name;
    };
    std::vector<FakeMonitor> monitors{{"HDMI-A-1"}, {"DP-2"}, {"eDP-1"}, {"DP-1"}};
    sortIntoSlots(monitors);
    ASSERT_EQ(monitors.size(), 4U);
    EXPECT_EQ(monitors[0].name, "DP-1");
    EXPECT_EQ(monitors[1].name, "DP-2");
    EXPECT_EQ(monitors[2].name, "HDMI-A-1");
    EXPECT_EQ(monitors[3].name, "eDP-1");
}
