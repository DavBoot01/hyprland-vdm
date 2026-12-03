#include "core/Homes.hpp"
#include "core/Identity.hpp"

#include <gtest/gtest.h>

using namespace VDM;

namespace {

/** @brief Two slots in group main (lanes 0 and 1) and a static third one (lane 2). */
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

SHome home(std::string identity, int lane) {
    SHome h;
    h.identity = std::move(identity);
    h.lane = lane;
    return h;
}

} // namespace

TEST(Homes, RecordKeepsTheFirstHome) {
    CHomeBook book;
    auto floating = home("home_2", 0);
    floating.floating = SRect{10, 20, 300, 200};
    book.record("0x1", floating);
    // A second merge (the display it was merged into is unplugged too): only the lane changes.
    book.record("0x1", home("embedded", 1));
    ASSERT_TRUE(book.find("0x1"));
    EXPECT_EQ(book.find("0x1")->identity, "home_2");
    EXPECT_EQ(book.find("0x1")->lane, 1);
    EXPECT_EQ(book.find("0x1")->floating, (SRect{10, 20, 300, 200}));
    EXPECT_FALSE(book.find("0x2"));
}

TEST(Homes, ForgottenWhenTheWindowLeavesItsLane) {
    CHomeBook book;
    for (const auto *a : {"0x1", "0x2", "0x3", "0x4"})
        book.record(a, home("home_2", 0));
    book.moved("0x1", 0);            // another desktop of the same display: kept
    book.moved("0x2", 1);            // another display
    book.moved("0x3", std::nullopt); // special, named or unmanaged workspace
    book.forget("0x4");              // closed
    book.moved("0x9", 1);            // not in the book: nothing
    EXPECT_TRUE(book.find("0x1"));
    EXPECT_FALSE(book.find("0x2"));
    EXPECT_FALSE(book.find("0x3"));
    EXPECT_FALSE(book.find("0x4"));
    EXPECT_EQ(book.entries().size(), 1U);
}

TEST(Homes, RestoreToTheDesktopTheWindowIsOnNow) {
    const auto m = docked({"DP-1", "DP-2", "eDP-1"});
    CHomeBook book;
    book.record("0xa", home("home_2", 0));
    book.record("0xb", home("home_2", 0));
    book.record("0xc", home("work_1", 0)); // its display is not back
    book.record("0xd", home("panel", 0));
    const std::vector<SSlotIdentity> slots{
        {&m.slots()[0], "home_1"}, {&m.slots()[1], "home_2"}, {&m.slots()[2], "panel"}};
    const auto plan = planRestore(book, m, slots,
                                  {{"0xa", 3}, {"0xb", 1}, {"0xc", 2}, {"0xd", 4}, {"0xe", 2}});
    ASSERT_EQ(plan.moves.size(), 3U);
    EXPECT_EQ(plan.moves[0].address, "0xa");
    EXPECT_EQ(plan.moves[0].workspace, 103); // desktop 3 on lane 1
    EXPECT_EQ(plan.moves[0].connector, "DP-2");
    EXPECT_EQ(plan.moves[1].workspace, 101);
    EXPECT_EQ(plan.moves[2].address, "0xd");
    EXPECT_EQ(plan.moves[2].workspace, 201); // a static slot: its only workspace
    EXPECT_TRUE(plan.dropped.empty());
}

TEST(Homes, AlreadyHomeOrUnmanagedIsDropped) {
    const auto m = docked({"DP-1", "DP-2"});
    CHomeBook book;
    book.record("0xa", home("home_2", 1)); // its display took the lane it was merged into
    book.record("0xb", home("home_2", 0));
    const std::vector<SSlotIdentity> slots{{&m.slots()[0], "home_1"}, {&m.slots()[1], "home_2"}};
    const auto plan = planRestore(book, m, slots, {{"0xa", 102}, {"0xb", 99}});
    EXPECT_TRUE(plan.moves.empty());
    EXPECT_EQ(plan.dropped, (std::vector<std::string>{"0xa", "0xb"}));
}

TEST(DisplayIdentity, DeclarationThenSerialThenConnector) {
    const SConnectedOutput msi{"DP-3", "Microstep", "MSI MD271QP", "PA4H351700135"};
    const SConnectedOutput panel{"eDP-1", "BOE", "0x0BCA", ""};
    EXPECT_EQ(displayIdentity(msi, "home_2"), "home_2");
    EXPECT_EQ(displayIdentity(msi, std::nullopt), "Microstep MSI MD271QP PA4H351700135");
    EXPECT_EQ(displayIdentity(panel, std::nullopt), "eDP-1");
}
