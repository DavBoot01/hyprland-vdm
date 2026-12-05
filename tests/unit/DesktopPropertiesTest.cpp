#include "core/DesktopModel.hpp"
#include "core/DesktopProperties.hpp"

#include <gtest/gtest.h>

using namespace VDM;

namespace {

SDesktopsConfig variable(int min, int max) {
    SDesktopsConfig c;
    c.min = min;
    c.max = max;
    return c;
}

CDesktopModel model(const SDesktopsConfig &config, std::vector<std::string> outputs = {"DP-1"}) {
    CDesktopModel m;
    m.configure(config);
    m.setOutputs(std::move(outputs));
    return m;
}

SDesktopProperties layout(std::string name) {
    SDesktopProperties p;
    p.layout = std::move(name);
    return p;
}

} // namespace

TEST(Gaps, OneToFourValuesAsCssMargins) {
    EXPECT_EQ(parseGaps("5"), (SGaps{5, 5, 5, 5}));
    EXPECT_EQ(parseGaps("5 10"), (SGaps{5, 10, 5, 10}));
    EXPECT_EQ(parseGaps("5 10 15"), (SGaps{5, 10, 15, 10}));
    EXPECT_EQ(parseGaps(" 5  10 15 20 "), (SGaps{5, 10, 15, 20}));
    EXPECT_FALSE(parseGaps("").has_value());
    EXPECT_FALSE(parseGaps("1 2 3 4 5").has_value());
    EXPECT_FALSE(parseGaps("-1").has_value());
    EXPECT_FALSE(parseGaps("1.5").has_value());
    EXPECT_FALSE(parseGaps("wide").has_value());
    EXPECT_EQ(gapsText({5, 5, 5, 5}), "5");
    EXPECT_EQ(gapsText({5, 10, 15, 20}), "5 10 15 20");
    EXPECT_EQ(parseGaps(gapsText({0, 4, 0, 4})), (SGaps{0, 4, 0, 4}));
}

TEST(DesktopProperties, OverlayAndResetFieldByField) {
    SDesktopProperties base = layout("dwindle");
    base.gapsIn = SGaps{5, 5, 5, 5};
    SDesktopProperties over;
    over.layout = "master";
    over.wallpaper = "/w.jpg";
    base.overlay(over);
    EXPECT_EQ(base.layout, "master");
    EXPECT_EQ(base.gapsIn, (SGaps{5, 5, 5, 5}));
    EXPECT_EQ(base.wallpaper, "/w.jpg");
    EXPECT_EQ(base.setFields(), (std::vector<std::string>{"layout", "gaps_in", "wallpaper"}));
    EXPECT_TRUE(base.reset({"gaps_in", "wallpaper"}));
    EXPECT_EQ(base.setFields(), (std::vector<std::string>{"layout"}));
    EXPECT_FALSE(base.reset({"layout", "colour"}));
    EXPECT_EQ(base.layout, "master") << "nothing is reset when a field is unknown";
}

TEST(DesktopProperties, Validation) {
    SDesktopProperties p;
    p.layout = "";
    p.borderSize = -1;
    p.wallpaper = "";
    p.layoutOpts = std::map<std::string, std::string>{{"", "x"}};
    EXPECT_EQ(validate(p), (std::vector<std::string>{
                               "field 'layout': must not be empty",
                               "field 'layout_opts': option names must not be empty",
                               "field 'border_size': must not be negative",
                               "field 'wallpaper': must not be empty"}));
    EXPECT_TRUE(validate(layout("master")).empty());
}

TEST(DesktopProperties, HomeIsExpandedAtTheStartOnly) {
    EXPECT_EQ(expandHome("~/Pictures/a.jpg", "/home/u"), "/home/u/Pictures/a.jpg");
    EXPECT_EQ(expandHome("~", "/home/u"), "/home/u");
    EXPECT_EQ(expandHome("/srv/~/a.jpg", "/home/u"), "/srv/~/a.jpg");
    EXPECT_EQ(expandHome("~other/a.jpg", "/home/u"), "~other/a.jpg");
    EXPECT_EQ(expandHome("~/a.jpg", ""), "~/a.jpg");
}

TEST(DesktopProperties, JsonHasTheFieldsSet) {
    EXPECT_EQ(propertiesJson({}), "{}");
    SDesktopProperties p = layout("master");
    p.layoutOpts = std::map<std::string, std::string>{{"orientation", "left"}};
    p.gapsOut = SGaps{0, 4, 0, 4};
    p.noShadow = true;
    p.wallpaper = "/a \"b\".jpg";
    EXPECT_EQ(propertiesJson(p), R"({"layout":"master","layout_opts":{"orientation":"left"},)"
                                 R"("gaps_out":[0,4,0,4],"no_shadow":true,"wallpaper":"/a \"b\".jpg"})");
}

TEST(DesktopProperties, RuntimeOverConfiguredOverDefaults) {
    SDesktopProperties defaults = layout("dwindle");
    defaults.wallpaper = "/default.jpg";
    SDesktopProperties configured = layout("master");
    SRuntimeProperties runtime{{}, false};
    runtime.properties.wallpaper = "/mine.jpg";

    const auto r = resolveProperties(defaults, &configured, &runtime);
    EXPECT_EQ(r.layout, "master");
    EXPECT_EQ(r.wallpaper, "/mine.jpg");
    EXPECT_EQ(resolveProperties(defaults, nullptr, nullptr), defaults);

    runtime.replacesConfigured = true;
    EXPECT_EQ(resolveProperties(defaults, &configured, &runtime).layout, "dwindle")
        << "a renumbered desktop does not take what is configured for its new number";
}

TEST(DesktopsConfig, PropertiesAreValidatedWithTheDesktopRange) {
    auto c = variable(2, 6);
    c.properties.borderSize = -2;
    c.desktops[3] = layout("master");
    c.desktops[7] = layout("master");
    c.desktops[0] = layout("");
    EXPECT_EQ(validate(c), (std::vector<std::string>{
                               "field 'border_size': must not be negative",
                               "vdm.desktop(0): the desktop must be between 1 and 6",
                               "vdm.desktop(0): field 'layout': must not be empty",
                               "vdm.desktop(7): the desktop must be between 1 and 6"}));
}

TEST(DesktopModelProperties, ResolvedPerDesktopAndStaticSlotsGetTheDefaults) {
    auto c = variable(3, 6);
    c.properties.wallpaper = "/default.jpg";
    c.desktops[2] = layout("master");
    c.desktops[2].wallpaper = "/two.jpg";
    c.desktops[5] = layout("scrolling");
    auto m = model(c);

    EXPECT_EQ(m.properties(1).wallpaper, "/default.jpg");
    EXPECT_FALSE(m.properties(1).layout);
    EXPECT_EQ(m.properties(2).layout, "master");
    EXPECT_EQ(m.properties(2).wallpaper, "/two.jpg");
    EXPECT_FALSE(m.properties(5).layout) << "desktop 5 does not exist yet";
    ASSERT_TRUE(m.checkCreate(std::nullopt));
    m.create(std::nullopt);
    m.create(std::nullopt);
    EXPECT_EQ(m.properties(5).layout, "scrolling") << "it gets its properties when created";
    EXPECT_EQ(m.properties(0), c.properties);

    const auto &slot = m.slots().front();
    m.setActiveDesktop(slot.group, 2);
    EXPECT_EQ(m.wallpaperOf(slot), (CDesktopModel::SSlotWallpaper{2, "/two.jpg"}));
}

TEST(DesktopModelProperties, SetAndResetLastUntilConfigure) {
    auto c = variable(3, 6);
    c.desktops[2] = layout("master");
    c.desktops[2].noShadow = true;
    auto m = model(c);

    SDesktopProperties p = layout("scrolling");
    p.gapsIn = SGaps{0, 0, 0, 0};
    ASSERT_TRUE(m.setProperties(2, p));
    EXPECT_EQ(m.properties(2).layout, "scrolling");
    EXPECT_EQ(m.properties(2).noShadow, true);
    ASSERT_TRUE(m.resetProperties(2, {"layout"}));
    EXPECT_EQ(m.properties(2).layout, "master") << "the configured value applies again";
    EXPECT_EQ(m.properties(2).gapsIn, (SGaps{0, 0, 0, 0}));
    ASSERT_TRUE(m.resetProperties(2, {}));
    EXPECT_TRUE(m.runtimeProperties().empty());

    EXPECT_EQ(m.setProperties(9, p).error().code, eErrorCode::NotFound);
    EXPECT_EQ(m.setProperties(1, layout("")).error().code, eErrorCode::BadArgument);
    EXPECT_EQ(m.resetProperties(1, {"colour"}).error().code, eErrorCode::BadArgument);

    ASSERT_TRUE(m.setProperties(1, p));
    m.configure(c);
    EXPECT_TRUE(m.runtimeProperties().empty()) << "a reload drops them";
}

TEST(DesktopModelProperties, DestroyShiftsWhatDesktopsHaveOfTheirOwn) {
    auto c = variable(1, 9);
    c.properties.wallpaper = "/default.jpg";
    c.desktops[3] = layout("master");
    c.desktops[4] = layout("scrolling");
    auto m = model(c);
    for (int i = 0; i < 4; ++i)
        m.create(std::nullopt); // 5 desktops
    SDesktopProperties w;
    w.wallpaper = "/five.jpg";
    ASSERT_TRUE(m.setProperties(5, w));

    m.destroy(*m.planDestroy(2));
    EXPECT_EQ(m.count(), 4);
    EXPECT_FALSE(m.properties(1).layout);
    EXPECT_EQ(m.properties(2).layout, "master") << "old 3";
    EXPECT_EQ(m.properties(3).layout, "scrolling") << "old 4";
    EXPECT_FALSE(m.properties(4).layout) << "old 5: not desktop 4's configured scrolling";
    EXPECT_EQ(m.properties(4).wallpaper, "/five.jpg");
    EXPECT_EQ(m.properties(3).wallpaper, "/default.jpg") << "the defaults stay";

    ASSERT_TRUE(m.resetProperties(4, {}));
    EXPECT_FALSE(m.properties(4).layout) << "still not desktop 4's configured properties";
}

TEST(DesktopModelProperties, RestoredFromASessionForDesktopsThatExist) {
    auto m = model(variable(2, 6));
    std::map<int, SRuntimeProperties> session;
    session[2] = {layout("master"), true};
    session[4] = {layout("master"), false};
    session[1] = {layout(""), false};
    m.restoreRuntimeProperties(session);
    EXPECT_EQ(m.runtimeProperties().size(), 1U);
    EXPECT_EQ(m.runtimeProperties().at(2), session[2]);
}

TEST(DesktopProperties, JsonReadsBackWhatItWrites) {
    SDesktopProperties p = layout("master");
    p.layoutOpts = std::map<std::string, std::string>{{"orientation", "left"}};
    p.gapsIn = SGaps{1, 2, 3, 4};
    p.borderSize = 0;
    p.decorate = false;
    p.wallpaper = "/a \"b\".jpg";
    EXPECT_EQ(propertiesFromJson(propertiesJson(p)), p);
    EXPECT_EQ(propertiesFromJson(R"({"gaps_out":"0 8","layout_opts":{"n":2,"b":true}})")->gapsOut,
              (SGaps{0, 8, 0, 8}));
    EXPECT_FALSE(propertiesFromJson(R"({"gaps_in":[1,2]})"));
    EXPECT_FALSE(propertiesFromJson(R"({"decorate":"no"})"));
    EXPECT_FALSE(propertiesFromJson("[]"));
}
