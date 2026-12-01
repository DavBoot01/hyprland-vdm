#include "core/WorkspaceScheme.hpp"

#include <gtest/gtest.h>

using namespace VDM::Scheme;

TEST(WorkspaceScheme, IdIsDesktopPlusLaneTimesStride) {
    EXPECT_EQ(workspaceIdFor(1, 0, 100), 1);
    EXPECT_EQ(workspaceIdFor(5, 0, 100), 5);
    EXPECT_EQ(workspaceIdFor(1, 1, 100), 101);
    EXPECT_EQ(workspaceIdFor(3, 2, 100), 203);
}

TEST(WorkspaceScheme, LanesNeverOverlapWhenStrideExceedsCount) {
    for (int count = 1; count <= 12; ++count) {
        const int stride = count + 1;
        for (int desktop = 1; desktop <= count; ++desktop)
            EXPECT_LT(workspaceIdFor(desktop, 0, stride), workspaceIdFor(1, 1, stride));
    }
}

TEST(WorkspaceScheme, IdsBeyond32BitsAreRepresentable) {
    EXPECT_EQ(workspaceIdFor(5, 3, 1'000'000'000), 3'000'000'005LL);
}
