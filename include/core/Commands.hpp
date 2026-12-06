#pragma once

/**
 * @file Commands.hpp
 * @brief Runtime operations as data, and the parser of `vdctl` (words or JSON). Pure.
 */

#include "core/AppRules.hpp"
#include "core/DesktopModel.hpp"
#include "core/Scratchpads.hpp"
#include "core/Result.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace VDM {

/** @brief Arguments of move_window / vdctl move. */
struct SMoveRequest {
    int desktop = 0;
    std::optional<std::string> window; ///< Address; nullopt: the focused window.
    std::optional<int> slot;           ///< Destination slot index…
    std::optional<std::string> output; ///< …or output; neither: the window's slot.
    std::optional<double> x, y;        ///< Floating only, relative to the destination output.
    bool follow = false;               ///< Switch the destination group to the desktop.
};

struct SSwitchCommand {
    SDesktopTarget target;
    std::optional<std::string> group, output;
    /// An explicit switch (vdctl, vdm.switch): desktops.back_and_forth applies to it.
    bool explicitSwitch = false;
};
struct SMoveCommand {
    SMoveRequest request;
};
struct SRenameCommand {
    int desktop = 0;
    std::string name;
};
struct SProfileCommand {
    std::string name; ///< "auto" goes back to automatic selection.
};
struct SFocusCommand {
    std::string window;
};
struct SSwapCommand {
    std::string window, with;
};

struct SExecCommand {
    std::string command;        ///< run with /bin/sh -c
    std::optional<int> desktop; ///< nullopt: the desktop the target's group shows
    SAppTarget target;
    bool follow = false;
};
struct SApplyRulesCommand {
    std::optional<std::string> window; ///< nullopt: every window
};
struct SCreateCommand {
    std::optional<std::string> name; ///< nullopt: configured name of its position, or number
};
struct SDestroyCommand {
    std::optional<int> desktop; ///< nullopt: the active desktop of the focused output's group
};
struct SLidCommand {
    std::string state; ///< "closed", "open", or "auto" (follow the device again)
};
struct SSessionCommand {
    std::string action; ///< "save" (write now) or "forget" (drop the places still waiting)
};
struct SLayoutCommand {
    std::string action; ///< "edit" (start arranging the displays by hand) or "cancel"
};
/** @brief vdctl desktop: set or reset a desktop's properties until the next reload (v0.9). */
struct SPropertiesCommand {
    std::optional<int> desktop; ///< nullopt: the active desktop of the focused output's group
    SDesktopProperties set;     ///< The fields to set (with reset unset).
    /// Set: reset these fields instead (empty: every runtime field).
    std::optional<std::vector<std::string>> reset;
};

/** @brief vdctl scratchpad: summon or dismiss, or move a window in or out (v0.10). */
struct SScratchpadCommand {
    std::string action;                ///< "toggle" or "move"
    std::string name;                  ///< A declared scratchpad of the current desktop.
    std::optional<std::string> window; ///< move only; nullopt: the focused window.
};

/** @brief vdctl sticky: a window on every desktop of its output, or not (v0.11). */
struct SStickyCommand {
    std::string action;                ///< "on", "off" or "toggle"
    std::optional<std::string> window; ///< nullopt: the focused window.
};

using SVdctlCommand =
    std::variant<SSwitchCommand, SMoveCommand, SRenameCommand, SProfileCommand, SFocusCommand,
                 SSwapCommand, SExecCommand, SApplyRulesCommand, SCreateCommand, SDestroyCommand,
                 SLidCommand, SSessionCommand, SLayoutCommand, SPropertiesCommand,
                 SScratchpadCommand, SStickyCommand>;

/**
 * @brief Parses the arguments of `vdctl` (what follows the command name).
 *
 * Word form: `switch <n|next|prev|last> [group=<g>|output=<o>]`,
 * `move <n> [window=<a>] [slot=<i>|output=<o>] [x=<px> y=<px>] [follow]`,
 * `rename <n> <name…>`, `profile <name|auto>`, `focus window=<a>`,
 * `swap window=<a> with=<a>`,
 * `exec [desktop=<n>] [slot=<i>|output=<o>|group=<g>] [follow] [--] <command…>`,
 * `apply_rules [window=<a>]`, `create [<name…>]`, `destroy [<n>|current]`,
 * `lid <closed|open|auto>`, `session <save|forget>`, `layout <edit|cancel>`,
 * `desktop <n|current> set <field>=<value>…` (gaps with commas, `layout_opts.<name>=<value>`),
 * `desktop <n|current> reset [<field>…]`, `scratchpad toggle <name>`,
 * `scratchpad move <name> [window=<a>]`, `sticky <on|off|toggle> [window=<a>]`. JSON form:
 * one object with an "op" field and the same parameters (see docs/schema/vdctl.schema.json).
 *
 * Errors are bad_argument; whether desktops, windows and outputs exist is checked later.
 */
Result<SVdctlCommand> parseVdctl(std::string_view args);

/** @brief Success answer: "ok" in text, {"ok":true,"seq":N[,"queued":true]} in JSON. */
/** @p desktop: the desktop a command created, in the JSON answer. */
std::string formatOk(bool json, uint64_t seq, bool queued = false,
                     std::optional<int> desktop = std::nullopt);

/** @brief Error answer: "error: <message>" in text, {"error":…,"code":…} in JSON. */
std::string formatError(bool json, const SError &error);

} // namespace VDM
