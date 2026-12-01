#include "core/Geometry.hpp"

#include <gtest/gtest.h>

using namespace VDM;

TEST(Geometry, CarryKeepsRelativePositionAndScales) {
    const SRect from{0, 0, 2000, 1000}, to{2000, 0, 1000, 500};
    EXPECT_EQ(carryToOutput({500, 250, 400, 200}, from, to), (SRect{2250, 125, 200, 100}));
}

TEST(Geometry, CarryBetweenEqualOutputsOnlyTranslates) {
    const SRect from{0, 0, 1920, 1080}, to{1920, 0, 1920, 1080};
    EXPECT_EQ(carryToOutput({100, 50, 800, 600}, from, to), (SRect{2020, 50, 800, 600}));
}

TEST(Geometry, PlaceIsRelativeToTheOutput) {
    EXPECT_EQ(placeOnOutput({0, 0, 400, 300}, {1920, 0, 1280, 720}, 100, 50),
              (SRect{2020, 50, 400, 300}));
}

TEST(Geometry, PlaceKeepsTheWindowInside) {
    const SRect output{1920, 0, 1280, 720};
    EXPECT_EQ(placeOnOutput({0, 0, 400, 300}, output, 2000, -20), (SRect{2800, 0, 400, 300}));
    // larger than the output: top-left corner
    EXPECT_EQ(placeOnOutput({0, 0, 2000, 900}, output, 50, 50), (SRect{1920, 0, 2000, 900}));
}

TEST(Geometry, AddressesAreNormalised) {
    EXPECT_EQ(normalizeAddress("0x55d1c2a0b3f0"), "0x55d1c2a0b3f0");
    EXPECT_EQ(normalizeAddress("55D1C2A0B3F0"), "0x55d1c2a0b3f0");
    EXPECT_EQ(normalizeAddress("0X0055d1"), "0x55d1");
    EXPECT_FALSE(normalizeAddress("0xzz"));
    EXPECT_FALSE(normalizeAddress(""));
    EXPECT_FALSE(normalizeAddress("0x"));
    EXPECT_FALSE(normalizeAddress("12345678901234567"));
}
