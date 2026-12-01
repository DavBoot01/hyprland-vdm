#include "core/Commands.hpp"

#include <gtest/gtest.h>

using namespace VDM;

namespace {

template <typename T>
T parsed(std::string_view text) {
    auto result = parseVdctl(text);
    EXPECT_TRUE(result) << text << ": " << (result ? "" : result.error().message);
    if (!result || !std::holds_alternative<T>(*result)) {
        ADD_FAILURE() << text << ": wrong operation";
        return T{};
    }
    return std::get<T>(*result);
}

std::string error(std::string_view text) {
    auto result = parseVdctl(text);
    EXPECT_FALSE(result) << text << " should fail";
    if (result)
        return "";
    EXPECT_EQ(result.error().code, eErrorCode::BadArgument);
    return result.error().message;
}

} // namespace

TEST(Vdctl, SwitchWords) {
    auto s = parsed<SSwitchCommand>("switch 2 output=DP-2");
    EXPECT_EQ(s.target.kind, SDesktopTarget::eKind::Number);
    EXPECT_EQ(s.target.number, 2);
    EXPECT_EQ(s.output, "DP-2");
    EXPECT_FALSE(s.group);
    EXPECT_EQ(parsed<SSwitchCommand>("  switch next ").target.kind, SDesktopTarget::eKind::Next);
    EXPECT_EQ(parsed<SSwitchCommand>("switch prev group=side").group, "side");
}

TEST(Vdctl, MoveWords) {
    auto m = parsed<SMoveCommand>("move 3 window=0x55d1 slot=1 x=10 y=20.5 follow").request;
    EXPECT_EQ(m.desktop, 3);
    EXPECT_EQ(m.window, "0x55d1");
    EXPECT_EQ(m.slot, 1);
    EXPECT_EQ(m.x, 10);
    EXPECT_EQ(m.y, 20.5);
    EXPECT_TRUE(m.follow);
    auto plain = parsed<SMoveCommand>("move 1").request;
    EXPECT_FALSE(plain.window);
    EXPECT_FALSE(plain.follow);
}

TEST(Vdctl, RenameKeepsTheRestOfTheLine) {
    auto r = parsed<SRenameCommand>("rename 2  Web and mail ");
    EXPECT_EQ(r.desktop, 2);
    EXPECT_EQ(r.name, "Web and mail");
}

TEST(Vdctl, OtherWords) {
    EXPECT_EQ(parsed<SProfileCommand>("profile auto").name, "auto");
    EXPECT_EQ(parsed<SFocusCommand>("focus window=55d1").window, "55d1");
    auto s = parsed<SSwapCommand>("swap window=0x1 with=0x2");
    EXPECT_EQ(s.window, "0x1");
    EXPECT_EQ(s.with, "0x2");
}

TEST(Vdctl, WordErrors) {
    EXPECT_NE(error("").find("missing operation"), std::string::npos);
    EXPECT_NE(error("jump 2").find("unknown operation 'jump'"), std::string::npos);
    EXPECT_NE(error("switch up").find("'up'"), std::string::npos);
    EXPECT_NE(error("switch 2 group=a output=b").find("not both"), std::string::npos);
    EXPECT_NE(error("switch 2 colour=red").find("unknown option 'colour'"), std::string::npos);
    EXPECT_NE(error("move 2 slot=1 output=DP-1").find("not both"), std::string::npos);
    EXPECT_NE(error("move 2 x=1").find("together"), std::string::npos);
    EXPECT_NE(error("move 2 slot=one").find("not a number"), std::string::npos);
    EXPECT_NE(error("move two").find("not a desktop number"), std::string::npos);
    EXPECT_NE(error("move 2 fast").find("unexpected 'fast'"), std::string::npos);
    EXPECT_NE(error("rename 2").find("usage"), std::string::npos);
    EXPECT_NE(error("focus").find("window"), std::string::npos);
    EXPECT_NE(error("swap window=0x1").find("usage"), std::string::npos);
}

TEST(Vdctl, JsonForm) {
    auto s = parsed<SSwitchCommand>(R"({"op":"switch","desktop":"next","output":"DP-2"})");
    EXPECT_EQ(s.target.kind, SDesktopTarget::eKind::Next);
    EXPECT_EQ(s.output, "DP-2");
    auto m = parsed<SMoveCommand>(
                 R"({"op":"move","desktop":3,"window":"0x55d1","output":"DP-2","follow":false})")
                 .request;
    EXPECT_EQ(m.desktop, 3);
    EXPECT_EQ(m.output, "DP-2");
    EXPECT_FALSE(m.follow);
    EXPECT_EQ(parsed<SRenameCommand>(R"({"op":"rename","desktop":1,"name":"Main desk"})").name,
              "Main desk");
    EXPECT_EQ(parsed<SFocusCommand>(R"({"op":"focus","window":"0x1"})").window, "0x1");
}

TEST(Vdctl, JsonErrors) {
    EXPECT_NE(error("{").find("not a JSON object"), std::string::npos);
    EXPECT_NE(error(R"({"desktop":2})").find("missing field 'op'"), std::string::npos);
    EXPECT_NE(error(R"({"op":"switch","desktop":"up"})").find("desktop"), std::string::npos);
    EXPECT_NE(error(R"({"op":"switch","desktop":"2"})").find("desktop"), std::string::npos);
    EXPECT_NE(error(R"({"op":"move","desktop":2,"colour":1})").find("unknown field"),
              std::string::npos);
    EXPECT_NE(error(R"({"op":"move","desktop":"2"})").find("integer"), std::string::npos);
    EXPECT_NE(error(R"({"op":"move"})").find("missing field 'desktop'"), std::string::npos);
    EXPECT_NE(error(R"({"op":"rename","desktop":1,"name":""})").find("empty"), std::string::npos);
    EXPECT_NE(error(R"({"op":"switch","desktop":1,"group":"a","output":"b"})").find("not both"),
              std::string::npos);
}
