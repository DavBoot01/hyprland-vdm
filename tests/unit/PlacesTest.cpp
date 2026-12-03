#include "core/Places.hpp"

#include <gtest/gtest.h>

using namespace VDM;

namespace {

SPlace place(std::string cls, std::string title, int desktop, std::string display) {
    SPlace p;
    p.appClass = std::move(cls);
    p.initialTitle = std::move(title);
    p.desktop = desktop;
    p.identity = std::move(display);
    return p;
}

/** @brief Slots in group main on lanes 0 and 1, a static third one (lane 2). */
CDesktopModel docked(std::vector<std::string> connectors) {
    CDesktopModel m;
    m.configure({});
    std::vector<SSlotSpec> specs;
    for (size_t i = 0; i < connectors.size(); ++i) {
        SSlotSpec spec;
        spec.connector = connectors[i];
        spec.isStatic = i == 2;
        specs.push_back(spec);
    }
    m.setSlots(specs);
    return m;
}

} // namespace

TEST(Places, TitleFirstThenClassInSavedOrder) {
    CPlaceBook book({place("kitty", "~/a", 2, "home_1"), place("kitty", "~/b", 3, "home_2"),
                     place("firefox", "Mozilla Firefox", 1, "home_1")});
    const auto b = book.take("kitty", "~/b");
    ASSERT_TRUE(b);
    EXPECT_EQ(b->desktop, 3);
    const auto other = book.take("kitty", "something else");
    ASSERT_TRUE(other) << "same class, any title";
    EXPECT_EQ(other->initialTitle, "~/a");
    EXPECT_FALSE(book.take("kitty", "~/a")) << "each place is taken once";
    EXPECT_FALSE(book.take("thunderbird", "Mail"));
    EXPECT_EQ(book.pending().size(), 1u);
}

TEST(Places, RulesClassFirstThenTitles) {
    CPlaceBook book({place("kitty", "~/a", 2, "home_1"), place("kitty", "~/b", 3, "home_2"),
                     place("kitty", "~/a", 4, "home_1"), place("mpv", "", 5, "home_2")});
    const auto rules = book.rules();
    ASSERT_EQ(rules.size(), 4u);
    EXPECT_EQ(rules[0].appClass, "kitty");
    EXPECT_FALSE(rules[0].initialTitle);
    EXPECT_EQ(rules[0].place.desktop, 2);
    EXPECT_EQ(rules[1].appClass, "mpv");
    EXPECT_FALSE(rules[1].initialTitle);
    EXPECT_EQ(rules[2].initialTitle, "~/a");
    EXPECT_EQ(rules[2].place.desktop, 2) << "the first place of the pair";
    EXPECT_EQ(rules[3].initialTitle, "~/b");

    (void)book.take("kitty", "~/a");
    EXPECT_EQ(book.rules()[0].place.desktop, 3) << "the class rule moves to the next place";
    EXPECT_EQ(book.rules()[3].initialTitle, "~/a");
    EXPECT_EQ(book.rules()[3].place.desktop, 4) << "and the pair's rule to its next one";
}

TEST(Places, ResolvesOnTheSlotOfItsDisplay) {
    const auto m = docked({"DP-1", "DP-2", "eDP-1"});
    const std::vector<SSlotIdentity> slots{{m.slotForLane(0), "home_1"},
                                           {m.slotForLane(1), "home_2"},
                                           {m.slotForLane(2), "embedded"}};
    EXPECT_EQ(resolvePlace(place("a", "", 3, "home_2"), m, slots),
              (SPlaceTarget{103, "DP-2", 1, false}));
    EXPECT_EQ(resolvePlace(place("a", "", 4, "embedded"), m, slots),
              (SPlaceTarget{201, "eDP-1", 2, false}))
        << "a static slot has only its own workspace";
    EXPECT_EQ(resolvePlace(place("a", "", 9, "home_1"), m, slots),
              (SPlaceTarget{5, "DP-1", 0, false}))
        << "a desktop beyond the number is the last one";
}

TEST(Places, DisplayWithoutSlotGoesToMainAway) {
    const auto m = docked({"eDP-1"});
    const std::vector<SSlotIdentity> slots{{m.slotForLane(0), "embedded"}};
    EXPECT_EQ(resolvePlace(place("a", "", 3, "home_2"), m, slots),
              (SPlaceTarget{3, "eDP-1", 0, true}));
    EXPECT_FALSE(resolvePlace(place("a", "", 3, "home_2"), CDesktopModel{}, {}));
}

TEST(Places, ExactRegex) {
    EXPECT_EQ(exactRegex("kitty"), "^kitty$");
    EXPECT_EQ(exactRegex("a.b (c)*"), "^a\\.b \\(c\\)\\*$");
    EXPECT_EQ(exactRegex("~/code [x]"), "^~/code \\[x\\]$");
}
