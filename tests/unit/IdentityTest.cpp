#include "core/Identity.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace VDM;

namespace {

/** @brief Connected outputs of a recorded `hyprctl -j monitors all` fixture. */
std::vector<SConnectedOutput> fixture(const std::string &name) {
    std::ifstream file(std::string(VDM_FIXTURES_DIR) + "/monitors-" + name + ".json");
    EXPECT_TRUE(file) << name;
    std::vector<SConnectedOutput> out;
    for (const auto &m : nlohmann::json::parse(file))
        out.push_back({m.at("name"), m.at("make"), m.at("model"), m.at("serial")});
    return out;
}

SOutputDecl decl(std::string name, std::optional<std::string> make,
                 std::optional<std::string> model, std::optional<std::string> serial) {
    SOutputDecl d;
    d.name = std::move(name);
    d.make = std::move(make);
    d.model = std::move(model);
    d.serial = std::move(serial);
    return d;
}

SOutputDecl byConnector(std::string name, std::string connector) {
    SOutputDecl d;
    d.name = std::move(name);
    d.connector = std::move(connector);
    return d;
}

/** @brief The outputs of the real kanshi configuration (configuration.md example). */
std::vector<SOutputDecl> kanshiOutputs() {
    return {byConnector("embedded", "eDP-1"),
            decl("home_1", "Microstep", "MSI MD271QP", "PA4H351900031"),
            decl("home_2", "Microstep", "MSI MD271QP", "PA4H351700135"),
            decl("work_1", "AOC", "U27B3M", "17ZQ9HA009275"),
            decl("work_2", "AOC", "U27V4G6B", "QABM3HA002578"),
            decl("meeting_437", std::nullopt, "65BDL3000Q", std::nullopt),
            decl("portable", std::nullopt, "A05-P156AT1", std::nullopt)};
}

} // namespace

TEST(Identity, HomeTwinsToldApartBySerial) {
    const auto ids = resolveIdentities(fixture("home"), kanshiOutputs());
    EXPECT_EQ(ids.declarationOf("eDP-1"), "embedded");
    EXPECT_EQ(ids.declarationOf("DP-4"), "home_1");
    EXPECT_EQ(ids.declarationOf("DP-3"), "home_2");
    EXPECT_TRUE(ids.warnings.empty());
    EXPECT_EQ(ids.connectorOf("home_1"), "DP-4");
    EXPECT_FALSE(ids.connectorOf("work_1"));
}

TEST(Identity, Work) {
    const auto ids = resolveIdentities(fixture("work"), kanshiOutputs());
    EXPECT_EQ(ids.declarationOf("DP-5"), "work_1");
    EXPECT_EQ(ids.declarationOf("DP-6"), "work_2");
    EXPECT_EQ(ids.declarationOf("eDP-1"), "embedded");
}

TEST(Identity, MeetingRoomWithAnUnknownProjector) {
    const auto ids = resolveIdentities(fixture("meeting"), kanshiOutputs());
    EXPECT_EQ(ids.declarationOf("HDMI-A-1"), "meeting_437"); // model only
    EXPECT_FALSE(ids.declarationOf("DP-2"));                 // unknown
    EXPECT_EQ(ids.matches.size(), 2U);
}

TEST(Identity, PortsDoNotMatter) {
    auto swapped = fixture("home");
    std::swap(swapped[1].connector, swapped[2].connector); // cables swapped
    const auto ids = resolveIdentities(swapped, kanshiOutputs());
    EXPECT_EQ(ids.declarationOf("DP-3"), "home_1");
    EXPECT_EQ(ids.declarationOf("DP-4"), "home_2");
}

TEST(Identity, FieldsCompareExactlyAfterTrimming) {
    const SConnectedOutput out{"DP-1", " Microstep ", "MSI MD271QP", ""};
    EXPECT_TRUE(selects(decl("a", "Microstep", std::nullopt, std::nullopt), out));
    EXPECT_FALSE(selects(decl("a", "microstep", std::nullopt, std::nullopt), out)); // case
    EXPECT_FALSE(selects(decl("a", "Micro", std::nullopt, std::nullopt), out));     // no prefix
    EXPECT_TRUE(selects(decl("a", std::nullopt, std::nullopt, ""), out)); // empty == empty
    EXPECT_FALSE(selects(decl("a", std::nullopt, std::nullopt, "X"), out));
    EXPECT_TRUE(selects(byConnector("a", "DP-1"), out));
    EXPECT_FALSE(selects(byConnector("a", "DP-2"), out));
}

TEST(Identity, MostSpecificDeclarationWins) {
    const auto out = fixture("home");
    const std::vector<SOutputDecl> decls{
        decl("any_msi", "Microstep", std::nullopt, std::nullopt),
        decl("msi_model", "Microstep", "MSI MD271QP", std::nullopt),
        decl("exact", "Microstep", "MSI MD271QP", "PA4H351900031")};
    const auto ids = resolveIdentities(out, decls);
    EXPECT_EQ(ids.declarationOf("DP-4"), "exact");
    EXPECT_EQ(ids.declarationOf("DP-3"), "msi_model");
}

TEST(Identity, ConnectorBeatsEdid) {
    const auto ids = resolveIdentities(
        fixture("home"), {decl("by_edid", "Microstep", "MSI MD271QP", "PA4H351900031"),
                          byConnector("by_port", "DP-4")});
    EXPECT_EQ(ids.declarationOf("DP-4"), "by_port");
}

TEST(Identity, TiesGoToTheFirstDeclaredWithAWarning) {
    const auto ids = resolveIdentities({{"DP-1", "AOC", "U27B3M", "1"}},
                                       {decl("first", "AOC", std::nullopt, std::nullopt),
                                        decl("second", std::nullopt, "U27B3M", std::nullopt)});
    EXPECT_EQ(ids.declarationOf("DP-1"), "first");
    ASSERT_EQ(ids.warnings.size(), 1U);
    EXPECT_NE(ids.warnings[0].find("first declared"), std::string::npos);
}

TEST(Identity, TwinsWithoutSerialFirstConnectorWins) {
    const auto ids =
        resolveIdentities(fixture("home"), {decl("msi", "Microstep", "MSI MD271QP", std::nullopt)});
    EXPECT_EQ(ids.declarationOf("DP-3"), "msi"); // DP-3 before DP-4
    EXPECT_FALSE(ids.declarationOf("DP-4"));
    ASSERT_EQ(ids.warnings.size(), 1U);
    EXPECT_NE(ids.warnings[0].find("add a serial"), std::string::npos);
}

TEST(Identity, NaturalOrderForTwins) {
    const auto ids = resolveIdentities({{"DP-10", "A", "M", ""}, {"DP-9", "A", "M", ""}},
                                       {decl("m", std::nullopt, "M", std::nullopt)});
    EXPECT_EQ(ids.declarationOf("DP-9"), "m");
}

TEST(Identify, EdidLinesRoundTrip) {
    for (const auto &output : fixture("home")) {
        const auto line = identifyLine(output, std::nullopt);
        EXPECT_NE(line.find("vdm.output(\""), std::string::npos) << line;
    }
    const SConnectedOutput msi{"DP-4", "Microstep", "MSI MD271QP", "PA4H351900031", 0, 0};
    EXPECT_EQ(
        identifyLine(msi, std::nullopt),
        R"(vdm.output("dp_4", { make = "Microstep", model = "MSI MD271QP", serial = "PA4H351900031" }))");
    EXPECT_EQ(
        identifyLine(msi, std::string("home_1")),
        R"(vdm.output("home_1", { make = "Microstep", model = "MSI MD271QP", serial = "PA4H351900031" }))");
}

TEST(Identify, EmptyEdidUsesTheConnectorAndQuotesAreEscaped) {
    EXPECT_EQ(identifyLine({"eDP-1", "", " ", "", 0, 0}, std::nullopt),
              R"(vdm.output("edp_1", { connector = "eDP-1" }))");
    EXPECT_EQ(identifyLine({"DP-1", "A\"B", "", "", 0, 0}, std::nullopt),
              R"(vdm.output("dp_1", { make = "A\"B" }))");
}
