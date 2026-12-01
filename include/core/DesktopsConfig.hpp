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

/** @brief Who shows the plugin's notifications. */
enum class eNotifyVia { Hyprland, Events, Both };

/** @brief Policy for extra outputs (used from v0.2; checked already). */
struct SExtraPolicy {
    std::string action = "extend"; ///< extend | mirror | disable
    std::string placement = "right";
    std::optional<std::string> mirrorOf;
    std::string mode = "preferred";
    std::optional<double> scale;                            ///< nullopt: auto
    std::optional<std::string> group = std::string("main"); ///< nullopt: static (false)

    bool operator==(const SExtraPolicy &) const = default;
};

/** @brief Everything vdm.defaults() can set. */
struct SDefaultsConfig {
    SExtraPolicy extra;
    int debounceMs = 500;
    bool notify = true;
    eNotifyVia notifyVia = eNotifyVia::Hyprland;

    bool operator==(const SDefaultsConfig &) const = default;
};

/**
 * @brief Checks the relations between fields (ranges, uniqueness, id limits).
 * @return One message per problem, each starting with "field '<lua name>': ".
 */
std::vector<std::string> validate(const SDesktopsConfig &config);

} // namespace VDM
