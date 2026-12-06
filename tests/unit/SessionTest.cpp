#include "core/Session.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace VDM;
namespace fs = std::filesystem;

namespace {

SSession sample() {
    SSession s;
    s.instance = "abc_1_2";
    s.savedAt = 1796320661000;
    s.plugin = "0.7.0";
    s.count = 6;
    s.names = {{4, "Notes"}, {6, ""}};
    SDesktopProperties p;
    p.layout = "master";
    p.layoutOpts = std::map<std::string, std::string>{{"orientation", "left"}};
    p.gapsOut = SGaps{0, 8, 0, 8};
    p.noShadow = false;
    p.wallpaper = "/w/two.jpg";
    s.properties = {{2, {p, false}}, {5, {SDesktopProperties{}, true}}};
    s.groups = {{"main", 3, 2}, {"side", 1, std::nullopt}};
    s.forcedProfile = "home";
    s.lidClosed = true;
    s.homes["0x55d1"] = SHome{"home_2", 0, SRect{10, 20, 800, 600}, 0};
    s.homes["0x55d2"] = SHome{"DELL U2720Q ABC123", 1, std::nullopt, 2};
    s.sticky = {"0x55d3", "0x55d4"};
    s.places = {
        {"firefox", "Mozilla Firefox", 2, "home_1", false, std::nullopt, 0, 0},
        {"kitty", "~/code", 3, "embedded", true, SRect{100, 50, 900, 700}, 0, 1},
        {"kitty", "scratch", 3, "home_1", false, std::nullopt, 0, 2, "term"},
        {"mpv", "video", 2, "home_1", false, SRect{0, 0, 640, 360}, 0, 4, std::nullopt, true},
    };
    s.pending = {{"thunderbird", "Mail", 4, "home_2", false, std::nullopt, 0, 3}};
    return s;
}

/** @brief A directory of its own, removed afterwards. */
struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("vdm-session-" + std::to_string(::getpid()) + "-" +
                                            ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() { fs::remove_all(path); }
};

void writeFile(const fs::path &p, const std::string &content) {
    fs::create_directories(p.parent_path());
    std::ofstream(p) << content;
}

} // namespace

TEST(Session, RoundTrip) {
    const auto s = sample();
    const auto back = Session::fromJson(Session::toJson(s));
    ASSERT_TRUE(back) << back.error();
    EXPECT_EQ(*back, s);
}

TEST(Session, EmptySessionRoundTrip) {
    const auto back = Session::fromJson(Session::toJson(SSession{}));
    ASSERT_TRUE(back) << back.error();
    EXPECT_EQ(*back, SSession{});
}

TEST(Session, MissingFieldsTakeDefaults) {
    const auto s = Session::fromJson(R"({ "format": 1, "places": [ { "class": "kitty" } ], "extra": 5 })");
    ASSERT_TRUE(s) << s.error();
    EXPECT_EQ(s->count, 0);
    EXPECT_FALSE(s->forcedProfile);
    EXPECT_FALSE(s->lidClosed);
    ASSERT_EQ(s->places.size(), 1u);
    EXPECT_EQ(s->places[0].desktop, 1);
    EXPECT_EQ(s->places[0].initialTitle, "");
}

TEST(Session, RefusesWhatItCannotRead) {
    for (const auto *text : {"not json", "[1, 2]", "{}", R"({ "format": 2 })",
                             R"({ "format": 1, "desktops": { "count": "five" } })",
                             R"({ "format": 1, "desktops": { "names": { "x": "a" } } })",
                             R"({ "format": 1, "lid": "half" })",
                             R"({ "format": 1, "places": [ { "desktop": 2 } ] })"}) {
        EXPECT_FALSE(Session::fromJson(text)) << text;
    }
    EXPECT_NE(Session::fromJson(R"({ "format": 2 })").error().find("newer"), std::string::npos);
}

TEST(Session, DefaultPath) {
    EXPECT_EQ(Session::defaultPath("/x/state", "/home/u"), fs::path("/x/state/hyprland-vdm/session.json"));
    EXPECT_EQ(Session::defaultPath(nullptr, "/home/u"),
              fs::path("/home/u/.local/state/hyprland-vdm/session.json"));
    EXPECT_EQ(Session::defaultPath("relative", "/home/u"),
              fs::path("/home/u/.local/state/hyprland-vdm/session.json"))
        << "XDG paths must be absolute";
    EXPECT_TRUE(Session::defaultPath(nullptr, nullptr).empty());
}

TEST(Session, WritesAtomicallyAndReadsBack) {
    TempDir dir;
    const auto file = dir.path / "deep" / "session.json";
    EXPECT_FALSE(*Session::read(file)) << "no file yet";
    ASSERT_TRUE(Session::writeAtomic(file, "one"));
    ASSERT_TRUE(Session::writeAtomic(file, "two"));
    EXPECT_EQ(**Session::read(file), "two");
    EXPECT_EQ(std::distance(fs::directory_iterator(file.parent_path()), fs::directory_iterator{}), 1)
        << "no temporary file left";

    Session::setAside(file);
    EXPECT_FALSE(fs::exists(file));
    EXPECT_TRUE(fs::exists(dir.path / "deep" / "session.json.bad"));
}

TEST(Session, LockPid) {
    EXPECT_EQ(Session::lockPid("1410\nwayland-1\n"), 1410);
    EXPECT_EQ(Session::lockPid("1410"), 1410);
    EXPECT_FALSE(Session::lockPid(""));
    EXPECT_FALSE(Session::lockPid("abc\n"));
    EXPECT_FALSE(Session::lockPid("-3\n"));
}

TEST(Session, InstanceRunning) {
    TempDir dir;
    const std::string self = std::to_string(::getpid());
    std::string comm;
    std::ifstream("/proc/self/comm") >> comm;

    writeFile(dir.path / "hypr" / "live" / "hyprland.lock", self + "\nwayland-1\n");
    writeFile(dir.path / "hypr" / "gone" / "hyprland.lock", "999999999\nwayland-2\n");
    EXPECT_TRUE(Session::instanceRunning(dir.path, "live", comm));
    EXPECT_FALSE(Session::instanceRunning(dir.path, "live", "Hyprland")) << "another program";
    EXPECT_FALSE(Session::instanceRunning(dir.path, "gone", comm)) << "stale directory";
    EXPECT_FALSE(Session::instanceRunning(dir.path, "missing", comm));
    EXPECT_FALSE(Session::instanceRunning(dir.path, "../hypr/live", comm));
}

TEST(Session, Ownership) {
    const auto running = [](std::string_view s) { return s == "other"; };
    EXPECT_EQ(Session::ownership("me", "me", running), Session::eOwnership::Reload);
    EXPECT_EQ(Session::ownership("other", "me", running), Session::eOwnership::Other);
    EXPECT_EQ(Session::ownership("old", "me", running), Session::eOwnership::Restart);
    EXPECT_EQ(Session::ownership("", "me", running), Session::eOwnership::Restart);
}

TEST(Session, PlanDesktops) {
    SSession s;
    s.count = 6;
    s.names = {{2, "Web2"}, {6, "Notes"}, {9, "Far"}};
    s.groups = {{"main", 5, 2}, {"side", 7, 1}, {"gone", 2, 1}, {"same", 3, 3}};
    const std::vector<std::string> groups{"main", "side", "same"};

    const auto variable = Session::planDesktops(s, 3, 3, 9, true, groups);
    EXPECT_EQ(variable.count, 6) << "the saved number, more than what is in use";
    EXPECT_EQ(variable.names, (std::map<int, std::string>{{2, "Web2"}, {6, "Notes"}}));
    ASSERT_EQ(variable.groups.size(), 2u) << "side's desktop 7 is beyond 6, gone has no slot";
    EXPECT_EQ(variable.groups[0], (SSessionGroup{"main", 5, 2}));
    EXPECT_EQ(variable.groups[1], (SSessionGroup{"same", 3, std::nullopt})) << "previous == active";
}

TEST(Session, PlanDesktopsWithinBounds) {
    SSession s;
    s.count = 12;
    s.groups = {{"main", 11, 10}};
    const auto clamped = Session::planDesktops(s, 2, 3, 9, true, {"main"});
    EXPECT_EQ(clamped.count, 9);
    EXPECT_TRUE(clamped.groups.empty()) << "desktop 11 no longer exists";

    s.count = 2;
    s.groups = {{"main", 4, 7}};
    const auto starting = Session::planDesktops(s, 4, 3, 9, true, {"main"});
    EXPECT_EQ(starting.count, 4) << "desktops with windows at load win over a smaller session";
    EXPECT_EQ(starting.groups[0].previous, std::nullopt) << "previous 7 does not exist";

    const auto fixed = Session::planDesktops(s, 4, 5, 5, false, {"main"});
    EXPECT_EQ(fixed.count, 5) << "a fixed count is the configuration's";
    EXPECT_EQ(fixed.groups[0].active, 4);
}

TEST(Session, PropertiesAreKeptForDesktopsThatStay) {
    auto s = sample();
    const auto plan = Session::planDesktops(s, 3, 3, 4, true, {"main"});
    EXPECT_EQ(plan.properties.size(), 1U) << "desktop 5 is beyond the maximum";
    EXPECT_EQ(plan.properties.at(2), s.properties.at(2));
    EXPECT_NE(Session::fromJson(R"({"format":1,"desktops":{"properties":{"2":{"set":{"colour":1}}}}})")
                  .error()
                  .find("no property 'colour'"),
              std::string::npos);
}
