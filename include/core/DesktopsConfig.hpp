#pragma once

/**
 * @file DesktopsConfig.hpp
 * @brief Settings declared with vdm.desktops() and their validation. Pure, unit-tested.
 */

#include "core/DesktopProperties.hpp"
#include "core/WorkspaceScheme.hpp"

#include <map>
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

/** @brief Spare desktops kept empty at the end (vdm.desktops{ dynamic = … }). */
struct SDynamicConfig {
    int spare = 1;
    int shrinkDelayMs = 1000; ///< Quiet time before an extra empty desktop is removed.

    bool operator==(const SDynamicConfig &) const = default;
};

/** @brief Everything vdm.desktops() can set; the defaults apply without a call. */
struct SDesktopsConfig {
    int count = Scheme::DEFAULT_DESKTOP_COUNT; ///< Fixed number; ignored with min/max/dynamic.
    bool countGiven = false;                   ///< count was written in vdm.desktops.
    std::optional<int> min;                    ///< Floor of a variable number.
    std::optional<int> max;                ///< Ceiling; default stride - 1, required with dynamic.
    std::optional<SDynamicConfig> dynamic; ///< nullopt: no spare desktops.
    std::vector<std::string> names;        ///< Entries beyond the maximum are ignored.
    int stride = Scheme::DEFAULT_STRIDE;
    int maxSlots = 4;
    eBinding binding = eBinding::Slot;
    bool wrap = true;
    bool backAndForth = false; ///< switch(d) to the shown desktop goes to the previous one
    bool syncExternal = true;
    std::string nameTemplate = "{name}:{target}";
    std::optional<SSwipeConfig> swipe; ///< nullopt: disabled.
    bool notify = false;
    /// Defaults of every desktop's properties (v0.9): the property fields of vdm.desktops.
    SDesktopProperties properties;
    /// vdm.desktop(n, spec) by desktop number (v0.9).
    std::map<int, SDesktopProperties> desktops;

    bool operator==(const SDesktopsConfig &) const = default;

    /** @brief The number of desktops is set at runtime (min, max or dynamic given). */
    bool variable() const { return min || max || dynamic; }
    /** @brief There are never fewer desktops: min (default 1), or count when fixed. */
    int minDesktops() const { return variable() ? min.value_or(1) : count; }
    /** @brief There are never more desktops: max (default stride - 1), or count when fixed. */
    int maxDesktops() const { return variable() ? max.value_or(stride - 1) : count; }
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
    bool restore = true; ///< Windows go back to their display when it returns (v0.6).
    bool persist = true; ///< The session is written and read back on load (v0.7).
    eNotifyVia notifyVia = eNotifyVia::Hyprland;

    bool operator==(const SDefaultsConfig &) const = default;
};

/**
 * @brief Checks the relations between fields (ranges, uniqueness, id limits).
 * @return One message per problem, each starting with "field '<lua name>': ".
 */
std::vector<std::string> validate(const SDesktopsConfig &config);

} // namespace VDM
