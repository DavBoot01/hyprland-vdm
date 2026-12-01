#pragma once

/**
 * @file Geometry.hpp
 * @brief Window placement arithmetic and window addresses. Pure, unit-tested.
 */

#include <optional>
#include <string>
#include <string_view>

namespace VDM {

/** @brief A rectangle in logical pixels, in Hyprland's layout coordinates. */
struct SRect {
    double x = 0, y = 0, w = 0, h = 0;

    bool operator==(const SRect &) const = default;
};

/**
 * @brief A floating window moved from @p from to @p to keeps its position and size
 *        relative to the output, scaled to the destination's size.
 */
SRect carryToOutput(const SRect &window, const SRect &from, const SRect &to);

/**
 * @brief Places a window at (@p x, @p y) relative to @p output's top-left corner, moved
 *        back inside the output if it would stick out. The size is kept.
 */
SRect placeOnOutput(const SRect &window, const SRect &output, double x, double y);

/**
 * @brief Canonical window address ("0x55d1c2a0b3f0") from "0x55D1…", "55d1…".
 * @return nullopt if @p address is not a hexadecimal number.
 */
std::optional<std::string> normalizeAddress(std::string_view address);

} // namespace VDM
