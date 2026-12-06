#include "core/Scratchpads.hpp"

#include <gtest/gtest.h>

using namespace VDM;

TEST(Scratchpads, NamesAreShortLowercaseWords) {
    EXPECT_FALSE(checkScratchpadName("term"));
    EXPECT_FALSE(checkScratchpadName("notes_2-x"));
    EXPECT_FALSE(checkScratchpadName(std::string(32, 'a')));
    EXPECT_TRUE(checkScratchpadName(""));
    EXPECT_TRUE(checkScratchpadName(std::string(33, 'a')));
    EXPECT_TRUE(checkScratchpadName("Term"));
    EXPECT_TRUE(checkScratchpadName("my term"));
    EXPECT_TRUE(checkScratchpadName("a:b"));
}

TEST(Scratchpads, WorkspaceNamesGoBothWays) {
    EXPECT_EQ(scratchpadWorkspace({3, "term"}), "special:vdm-3-term");
    EXPECT_EQ(parseScratchpadWorkspace("special:vdm-3-term"), (SScratchpadRef{3, "term"}));
    EXPECT_EQ(parseScratchpadWorkspace("vdm-12-my-notes"), (SScratchpadRef{12, "my-notes"}));
    for (const auto *other : {"special:magic", "special:vdm-term", "special:vdm-0-term",
                              "special:vdm-03-term", "special:vdm-3-", "special:vdm-3-Term",
                              "special:vdm--3-term", "special:vdm-x3-term", "3"})
        EXPECT_FALSE(parseScratchpadWorkspace(other)) << other;
}

TEST(Scratchpads, ToggleOpensClosesMovesAndLaunches) {
    EXPECT_EQ(planToggle(std::nullopt, "DP-1", true, true), eScratchpadToggle::Open);
    EXPECT_EQ(planToggle(std::nullopt, "DP-1", false, false), eScratchpadToggle::Open);
    EXPECT_EQ(planToggle(std::nullopt, "DP-1", false, true), eScratchpadToggle::OpenAndExec);
    EXPECT_EQ(planToggle("DP-1", "DP-1", false, true), eScratchpadToggle::Close);
    EXPECT_EQ(planToggle("DP-2", "DP-1", true, false), eScratchpadToggle::MoveHere);
}

TEST(Scratchpads, ASwitchClosesOnlyTheLeftDesktopsScratchpadsOfTheGroup) {
    const std::map<std::string, SScratchpadRef> open{
        {"DP-1", {2, "term"}}, {"DP-2", {3, "term"}}, {"eDP-1", {2, "notes"}}};
    EXPECT_EQ(closedBySwitch(open, {"DP-1", "DP-2"}, 2), (std::vector<std::string>{"DP-1"}));
    EXPECT_EQ(closedBySwitch(open, {"DP-1", "DP-2"}, 3), (std::vector<std::string>{"DP-2"}));
    EXPECT_TRUE(closedBySwitch(open, {"DP-1", "DP-2"}, 1).empty());
    EXPECT_TRUE(closedBySwitch({}, {"DP-1"}, 2).empty());
}

TEST(Scratchpads, DestroyMergesIntoThePreviousDesktopAndShiftsTheFollowing) {
    const std::set<SScratchpadRef> with{{1, "term"}, {3, "term"}, {4, "term"}, {5, "notes"}};
    EXPECT_EQ(renumberScratchpads(with, 3, 5),
              (std::vector<SScratchpadMove>{{{5, "notes"}, {4, "notes"}},
                                            {{3, "term"}, {2, "term"}},
                                            {{4, "term"}, {3, "term"}}}));
    // Desktop 1: its scratchpads stay, desktop 2's join them.
    const std::set<SScratchpadRef> first{{1, "term"}, {2, "term"}, {3, "term"}};
    EXPECT_EQ(renumberScratchpads(first, 1, 3),
              (std::vector<SScratchpadMove>{{{2, "term"}, {1, "term"}},
                                            {{3, "term"}, {2, "term"}}}));
    // The last desktop: only its own merge.
    EXPECT_EQ(renumberScratchpads(with, 5, 5),
              (std::vector<SScratchpadMove>{{{5, "notes"}, {4, "notes"}}}));
    EXPECT_TRUE(renumberScratchpads({{1, "term"}, {2, "term"}}, 3, 3).empty());
}

TEST(Scratchpads, OpenScratchpadsFollowTheirDesktops) {
    const std::map<std::string, SScratchpadRef> open{
        {"DP-1", {2, "term"}}, {"DP-2", {3, "term"}}, {"DP-3", {4, "notes"}}};
    EXPECT_EQ(renumberOpenScratchpads(open, 3),
              (std::map<std::string, SScratchpadRef>{{"DP-1", {2, "term"}}, {"DP-3", {3, "notes"}}}))
        << "desktop 3's term merges into desktop 2's, open on DP-1: DP-2's closes";
    EXPECT_EQ(renumberOpenScratchpads({{"DP-2", {3, "term"}}}, 3),
              (std::map<std::string, SScratchpadRef>{{"DP-2", {2, "term"}}}))
        << "alone, the destroyed desktop's scratchpad stays open as the one it joins";
    EXPECT_EQ(renumberOpenScratchpads({{"DP-1", {1, "term"}}}, 1),
              (std::map<std::string, SScratchpadRef>{{"DP-1", {1, "term"}}}));
}
