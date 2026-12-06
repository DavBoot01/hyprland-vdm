#pragma once

/**
 * @file Scratchpads.hpp
 * @brief Every desktop's named scratchpads, special workspaces special:vdm-<n>-<name>
 *        (docs/design.md, Scratchpads). Pure, unit-tested.
 *
 * A scratchpad has no state of its own beyond its windows and the output it is open on:
 * Hyprland destroys a special workspace that is closed and empty. What is decided here is
 * which workspace a scratchpad is, what a toggle does, which ones a switch closes and how
 * destroying a desktop renumbers them.
 */

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief A scratchpad declared with vdm.scratchpad(name, spec). */
struct SScratchpadSpec {
    std::string name;
    std::optional<std::string> exec; ///< Run with /bin/sh -c when summoned with no window.

    bool operator==(const SScratchpadSpec &) const = default;
};

/** @brief Longest scratchpad name. */
inline constexpr size_t MAX_SCRATCHPAD_NAME = 32;

/**
 * @brief Checks a scratchpad name: 1 to 32 characters among a–z, 0–9, '_' and '-'.
 * @return A message, or nullopt when the name is valid.
 */
std::optional<std::string> checkScratchpadName(std::string_view name);

/** @brief One scratchpad of one desktop. */
struct SScratchpadRef {
    int desktop = 0;
    std::string name;

    bool operator==(const SScratchpadRef &) const = default;
    auto operator<=>(const SScratchpadRef &) const = default;
};

/** @brief Prefix of the plugin's special workspaces, after "special:". */
inline constexpr std::string_view SCRATCHPAD_PREFIX = "vdm-";

/** @brief The special workspace of a scratchpad: "special:vdm-<desktop>-<name>". */
std::string scratchpadWorkspace(const SScratchpadRef &ref);

/**
 * @brief The scratchpad a workspace name is, with or without its "special:" prefix: one of
 *        the plugin's when it reads "vdm-<n>-<name>" with n ≥ 1 and a valid name.
 */
std::optional<SScratchpadRef> parseScratchpadWorkspace(std::string_view workspace);

/** @brief What summoning a scratchpad does. */
enum class eScratchpadToggle {
    Open,        ///< Show it on the focused output.
    OpenAndExec, ///< Show it, and run its command: it has no window.
    MoveHere,    ///< It is open on another output: show it on the focused one instead.
    Close,       ///< It is open on the focused output: hide it.
};

/**
 * @brief What a toggle does, from where the scratchpad is open (a connector, or nullopt),
 *        the focused output, whether it has windows and whether it declares a command.
 */
eScratchpadToggle planToggle(const std::optional<std::string> &openOn, std::string_view focused,
                             bool hasWindows, bool hasExec);

/**
 * @brief The outputs whose open scratchpad a switch closes: those of @p groupConnectors
 *        showing a scratchpad of @p left, the desktop the group leaves.
 * @param open  The scratchpad open on each output, by connector.
 */
std::vector<std::string> closedBySwitch(const std::map<std::string, SScratchpadRef> &open,
                                        const std::set<std::string> &groupConnectors, int left);

/** @brief A scratchpad's windows go to another scratchpad's workspace. */
struct SScratchpadMove {
    SScratchpadRef from, to;

    bool operator==(const SScratchpadMove &) const = default;
};

/**
 * @brief What destroying desktop @p destroyed (of @p count) does to the scratchpads that have
 *        windows: those of the destroyed desktop go to the previous desktop's of the same name
 *        (desktop 1: they stay, desktop 2's join them), the following desktops' move down by
 *        one. In order: by name, desktops increasing, so that every destination was emptied
 *        first (but the merge target).
 */
std::vector<SScratchpadMove> renumberScratchpads(const std::set<SScratchpadRef> &withWindows,
                                                 int destroyed, int count);

/**
 * @brief The scratchpads open after destroying @p destroyed: each under its desktop's new
 *        number. Where two become the same scratchpad, the one that kept its number stays
 *        open and the other is left out (closed).
 */
std::map<std::string, SScratchpadRef>
renumberOpenScratchpads(const std::map<std::string, SScratchpadRef> &open, int destroyed);

} // namespace VDM
