#include "core/Swipe.hpp"

#include <gtest/gtest.h>

using namespace VDM;

namespace {

CSwipeTracker tracker(bool invert = false) {
    CSwipeTracker t;
    t.configure(SSwipeConfig{3, 300, invert});
    return t;
}

} // namespace

TEST(Swipe, LeftSwipePastTheDistanceGoesToTheNextDesktop) {
    auto t = tracker();
    EXPECT_TRUE(t.begin(3, true));
    for (int i = 0; i < 10; ++i)
        EXPECT_TRUE(t.update(-35, 2).cancel);
    const auto end = t.end(false);
    EXPECT_TRUE(end.cancel);
    EXPECT_EQ(end.step, +1);
}

TEST(Swipe, RightSwipeGoesBackAndInvertSwaps) {
    auto t = tracker();
    t.begin(3, true);
    t.update(400, 0);
    EXPECT_EQ(t.end(false).step, -1);
    auto inv = tracker(true);
    inv.begin(3, true);
    inv.update(400, 0);
    EXPECT_EQ(inv.end(false).step, +1);
}

TEST(Swipe, ShortOrCancelledSwipesDoNothing) {
    auto t = tracker();
    t.begin(3, true);
    t.update(-100, 0);
    EXPECT_FALSE(t.end(false).step);
    t.begin(3, true);
    t.update(-400, 0);
    const auto end = t.end(true);
    EXPECT_TRUE(end.cancel);
    EXPECT_FALSE(end.step);
}

TEST(Swipe, OtherFingersOrOutputsAreLeftToHyprland) {
    auto t = tracker();
    EXPECT_FALSE(t.begin(4, true));
    EXPECT_FALSE(t.update(-400, 0).cancel);
    EXPECT_FALSE(t.end(false).cancel);
    EXPECT_FALSE(t.begin(3, false)); // static or unmanaged output
    EXPECT_FALSE(t.update(-400, 0).cancel);
    CSwipeTracker disabled;
    EXPECT_FALSE(disabled.begin(3, true));
}

TEST(Swipe, VerticalSwipesAreGivenBack) {
    auto t = tracker();
    EXPECT_TRUE(t.begin(3, true));
    EXPECT_TRUE(t.update(1, 8).cancel); // undecided, held
    const auto decided = t.update(2, 15);
    EXPECT_TRUE(decided.cancel);
    EXPECT_TRUE(decided.giveBack);
    ASSERT_EQ(t.held().size(), 2U);       // replay these after the begin
    EXPECT_EQ(t.fingers(), 3U);
    EXPECT_FALSE(t.update(0, 30).cancel); // passed through from now on
    EXPECT_FALSE(t.end(false).cancel);
}

TEST(Swipe, TooShortToDecideIsSwallowed) {
    auto t = tracker();
    t.begin(3, true);
    t.update(3, 2);
    const auto end = t.end(false);
    EXPECT_TRUE(end.cancel);
    EXPECT_FALSE(end.step);
}
