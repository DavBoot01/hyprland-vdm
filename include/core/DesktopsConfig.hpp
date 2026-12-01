#pragma once

/**
 * @file DesktopsConfig.hpp
 * @brief Settings declared with vdm.desktops() and their validation. Pure, unit-tested.
 */

#include "core/WorkspaceScheme.hpp"

#include <optional>
#include <string>
#include <vector>

namespace VDM {

/** @brief Workspace binding of an output: its lane follows the slot or the display. */
enum class eBinding { Slot, Output };

/** @brief Swipe gesture between desktops. */
struct SSwipeConfig {
    int fingers = 3;
    int distance = 300; ///< Logical pixels that complete the swipe.
    bool invert = false;

    bool operator==(const SSwipeConfig &) const = default;
};

/** @brief Everything vdm.desktops() can set; the defaults apply without a call. */
struct SDesktopsConfig {
    int count = Scheme::DEFAULT_DESKTOP_COUNT;
    std::vector<std::string> names; ///< Entries beyond count are ignored.
    int stride = Scheme::DEFAULT_STRIDE;
    int maxSlots = 4;
    eBinding binding = eBinding::Slot;
    bool wrap = true;
    bool syncExternal = true;
    std::string nameTemplate = "{name}:{target}";
    std::optional<SSwipeConfig> swipe; ///< nullopt: disabled.
    bool notify = false;

    bool operator==(const SDesktopsConfig &) const = default;
};

/**
 * @brief Checks the relations between fields (ranges, uniqueness, id limits).
 * @return One message per problem, each starting with "field '<lua name>': ".
 */
std::vector<std::string> validate(const SDesktopsConfig &config);

} // namespace VDM
