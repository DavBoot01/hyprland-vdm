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
    EXPECT_EQ(parsed<SSwitchCommand>("switch last").target.kind, SDesktopTarget::eKind::Last);
    EXPECT_TRUE(parsed<SSwitchCommand>("switch 3").explicitSwitch);
}

TEST(Vdctl, Lid) {
    EXPECT_EQ(parsed<SLidCommand>("lid closed").state, "closed");
    EXPECT_EQ(parsed<SLidCommand>(R"({"op":"lid","state":"auto"})").state, "auto");
    EXPECT_NE(error("lid").find("usage"), std::string::npos);
    EXPECT_NE(error("lid half").find("not closed, open or auto"), std::string::npos);
    EXPECT_NE(error(R"({"op":"lid"})").find("state"), std::string::npos);
}

TEST(Vdctl, Session) {
    EXPECT_EQ(parsed<SSessionCommand>("session save").action, "save");
    EXPECT_EQ(parsed<SSessionCommand>(R"({"op":"session","action":"forget"})").action, "forget");
    EXPECT_NE(error("session").find("usage"), std::string::npos);
    EXPECT_NE(error("session drop").find("not save or forget"), std::string::npos);
    EXPECT_NE(error(R"({"op":"session"})").find("action"), std::string::npos);
}

TEST(Vdctl, Layout) {
    EXPECT_EQ(parsed<SLayoutCommand>("layout edit").action, "edit");
    EXPECT_EQ(parsed<SLayoutCommand>(R"({"op":"layout","action":"cancel"})").action, "cancel");
    EXPECT_NE(error("layout").find("usage"), std::string::npos);
    EXPECT_NE(error("layout done").find("not edit or cancel"), std::string::npos);
    EXPECT_NE(error(R"({"op":"layout","action":"edit","x":1})").find("unknown field"),
              std::string::npos);
}

TEST(Vdctl, DesktopProperties) {
    auto c = parsed<SPropertiesCommand>(
        "desktop 3 set layout=master layout_opts.orientation=left gaps_out=0,8 border_size=0 "
        "no_shadow=true wallpaper=/w/a.jpg");
    EXPECT_EQ(c.desktop, 3);
    EXPECT_FALSE(c.reset);
    EXPECT_EQ(c.set.layout, "master");
    EXPECT_EQ(c.set.layoutOpts, (std::map<std::string, std::string>{{"orientation", "left"}}));
    EXPECT_EQ(c.set.gapsOut, (SGaps{0, 8, 0, 8}));
    EXPECT_EQ(c.set.borderSize, 0);
    EXPECT_EQ(c.set.noShadow, true);
    EXPECT_EQ(c.set.wallpaper, "/w/a.jpg");

    auto r = parsed<SPropertiesCommand>("desktop current reset layout gaps_out");
    EXPECT_FALSE(r.desktop);
    EXPECT_EQ(r.reset, (std::vector<std::string>{"layout", "gaps_out"}));
    EXPECT_EQ(parsed<SPropertiesCommand>("desktop 2 reset").reset, std::vector<std::string>{});

    auto j = parsed<SPropertiesCommand>(
        R"({"op":"desktop","desktop":2,"set":{"layout":"scrolling","gaps_in":4,"gaps_out":"0 8",
            "layout_opts":{"direction":"right","n":2,"b":true},"decorate":false}})");
    EXPECT_EQ(j.desktop, 2);
    EXPECT_EQ(j.set.gapsIn, (SGaps{4, 4, 4, 4}));
    EXPECT_EQ(j.set.gapsOut, (SGaps{0, 8, 0, 8}));
    EXPECT_EQ(j.set.layoutOpts,
              (std::map<std::string, std::string>{{"direction", "right"}, {"n", "2"}, {"b", "true"}}));
    EXPECT_EQ(j.set.decorate, false);
    EXPECT_EQ(parsed<SPropertiesCommand>(R"({"op":"desktop","desktop":"current","reset":[]})").reset,
              std::vector<std::string>{});

    EXPECT_NE(error("desktop 2").find("usage"), std::string::npos);
    EXPECT_NE(error("desktop 2 set").find("at least one"), std::string::npos);
    EXPECT_NE(error("desktop 2 set colour=red").find("no property 'colour'"), std::string::npos);
    EXPECT_NE(error("desktop 2 set no_shadow=yes").find("not true or false"), std::string::npos);
    EXPECT_NE(error("desktop 2 set gaps_in=-1").find("negative"), std::string::npos);
    EXPECT_NE(error("desktop 2 set layout=").find("<field>=<value>"), std::string::npos);
    EXPECT_NE(error("desktop 2 set border_size=-1").find("must not be negative"), std::string::npos);
    EXPECT_NE(error("desktop 2 reset colour").find("no property 'colour'"), std::string::npos);
    EXPECT_NE(error("desktop two set layout=master").find("not a desktop number"), std::string::npos);
    EXPECT_NE(error(R"({"op":"desktop","desktop":2})").find("either 'set' or 'reset'"), std::string::npos);
    EXPECT_NE(error(R"({"op":"desktop","desktop":2,"set":{"gaps_in":true}})").find("set: field 'gaps_in'"),
              std::string::npos);
    EXPECT_NE(error(R"({"op":"desktop","desktop":2,"set":{"layout":"a"},"reset":[]})").find("either"),
              std::string::npos);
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
    EXPECT_EQ(parsed<SSwitchCommand>(R"({"op":"switch","desktop":"last"})").target.kind,
              SDesktopTarget::eKind::Last);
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

TEST(Vdctl, ExecWords) {
    const auto e = parsed<SExecCommand>("exec desktop=4 output=laptop follow thunderbird -P work");
    EXPECT_EQ(e.command, "thunderbird -P work");
    EXPECT_EQ(e.desktop, 4);
    EXPECT_TRUE(e.follow);
    EXPECT_EQ(e.target, (SAppTarget{SAppTarget::eKind::Output, 0, "laptop"}));

    const auto plain = parsed<SExecCommand>("exec  kitty   --class  x");
    EXPECT_EQ(plain.command, "kitty   --class  x");
    EXPECT_FALSE(plain.desktop);
    EXPECT_EQ(plain.target.kind, SAppTarget::eKind::Focused);

    // "--" ends the options: the command may start with an option-like word.
    EXPECT_EQ(parsed<SExecCommand>("exec slot=1 -- follow --me").command, "follow --me");
    EXPECT_EQ(parsed<SExecCommand>("exec slot=1 -- follow").target.slot, 1);
}

TEST(Vdctl, ExecErrors) {
    EXPECT_NE(error("exec").find("usage"), std::string::npos);
    EXPECT_NE(error("exec desktop=2 --").find("usage"), std::string::npos);
    EXPECT_NE(error("exec slot=0 group=work kitty").find("at most one"), std::string::npos);
    EXPECT_NE(error("exec desktop=x kitty").find("not a desktop number"), std::string::npos);
}

TEST(Vdctl, ExecAndApplyRulesJson) {
    const auto e = parsed<SExecCommand>(
        R"({"op":"exec","command":"kitty","desktop":2,"group":"work","follow":true})");
    EXPECT_EQ(e.command, "kitty");
    EXPECT_EQ(e.desktop, 2);
    EXPECT_EQ(e.target, (SAppTarget{SAppTarget::eKind::Group, 0, "work"}));
    EXPECT_TRUE(e.follow);
    EXPECT_EQ(parsed<SExecCommand>(R"({"op":"exec","command":"x","slot":1})").target.slot, 1);
    EXPECT_NE(error(R"({"op":"exec"})").find("command"), std::string::npos);
    EXPECT_NE(error(R"({"op":"exec","command":"  "})").find("empty"), std::string::npos);

    EXPECT_FALSE(parsed<SApplyRulesCommand>("apply_rules").window);
    EXPECT_EQ(parsed<SApplyRulesCommand>("apply_rules window=0x1").window, "0x1");
    EXPECT_EQ(parsed<SApplyRulesCommand>(R"({"op":"apply_rules","window":"0x2"})").window, "0x2");
    EXPECT_NE(error("apply_rules 3").find("unexpected"), std::string::npos);
}

TEST(Vdctl, CreateAndDestroy) {
    EXPECT_FALSE(parsed<SCreateCommand>("create").name);
    EXPECT_EQ(parsed<SCreateCommand>("create  Notes and more ").name, "Notes and more");
    EXPECT_FALSE(parsed<SDestroyCommand>("destroy").desktop);
    EXPECT_FALSE(parsed<SDestroyCommand>("destroy current").desktop);
    EXPECT_EQ(parsed<SDestroyCommand>("destroy 3").desktop, 3);
    EXPECT_FALSE(error("destroy two").empty());
    EXPECT_FALSE(error("destroy 2 3").empty());

    EXPECT_FALSE(parsed<SCreateCommand>(R"({"op":"create"})").name);
    EXPECT_EQ(parsed<SCreateCommand>(R"({"op":"create","name":"Notes"})").name, "Notes");
    EXPECT_FALSE(error(R"({"op":"create","name":""})").empty());
    EXPECT_FALSE(error(R"({"op":"create","name":3})").empty());
    EXPECT_FALSE(parsed<SDestroyCommand>(R"({"op":"destroy"})").desktop);
    EXPECT_FALSE(parsed<SDestroyCommand>(R"({"op":"destroy","desktop":"current"})").desktop);
    EXPECT_EQ(parsed<SDestroyCommand>(R"({"op":"destroy","desktop":2})").desktop, 2);
    EXPECT_FALSE(error(R"({"op":"destroy","desktop":"last"})").empty());
    EXPECT_FALSE(error(R"({"op":"destroy","colour":1})").empty());
}

TEST(Vdctl, OkCarriesTheCreatedDesktop) {
    EXPECT_EQ(formatOk(true, 4, false, 6), R"({"desktop":6,"ok":true,"seq":4})");
    EXPECT_EQ(formatOk(false, 4, false, 6), "ok 6\n");
    EXPECT_EQ(formatOk(true, 4), R"({"ok":true,"seq":4})");
}

TEST(Vdctl, Sticky) {
    const auto toggle = parsed<SStickyCommand>("sticky toggle");
    EXPECT_EQ(toggle.action, "toggle");
    EXPECT_FALSE(toggle.window);
    const auto on = parsed<SStickyCommand>("sticky on window=0x55d1");
    EXPECT_EQ(on.action, "on");
    EXPECT_EQ(on.window, "0x55d1");
    const auto json = parsed<SStickyCommand>(R"({"op":"sticky","action":"off","window":"0x1"})");
    EXPECT_EQ(json.action, "off");
    EXPECT_EQ(json.window, "0x1");
    EXPECT_NE(error("sticky").find("usage"), std::string::npos);
    EXPECT_NE(error("sticky pin").find("not on, off or toggle"), std::string::npos);
    EXPECT_FALSE(error("sticky on window=").empty());
    EXPECT_NE(error(R"({"op":"sticky"})").find("action"), std::string::npos);
    EXPECT_NE(error(R"({"op":"sticky","action":"on","name":"x"})").find("unknown field"),
              std::string::npos);
}

TEST(Vdctl, Scratchpad) {
    const auto toggle = parsed<SScratchpadCommand>("scratchpad toggle term");
    EXPECT_EQ(toggle.action, "toggle");
    EXPECT_EQ(toggle.name, "term");
    EXPECT_FALSE(toggle.window);
    const auto move = parsed<SScratchpadCommand>("scratchpad move notes window=0x55d1");
    EXPECT_EQ(move.action, "move");
    EXPECT_EQ(move.window, "0x55d1");
    const auto json = parsed<SScratchpadCommand>(R"({"op":"scratchpad","action":"move","name":"term"})");
    EXPECT_EQ(json.name, "term");
    EXPECT_FALSE(json.window);
    EXPECT_NE(error("scratchpad toggle").find("usage"), std::string::npos);
    EXPECT_NE(error("scratchpad open term").find("not toggle or move"), std::string::npos);
    EXPECT_NE(error("scratchpad toggle Term").find("only a-z"), std::string::npos);
    EXPECT_NE(error("scratchpad toggle term window=0x1").find("move only"), std::string::npos);
    EXPECT_NE(error(R"({"op":"scratchpad","action":"toggle"})").find("name"), std::string::npos);
    EXPECT_NE(error(R"({"op":"scratchpad","action":"toggle","name":"t","x":1})").find("unknown field"),
              std::string::npos);
}
