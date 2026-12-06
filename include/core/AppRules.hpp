#pragma once

/**
 * @file AppRules.hpp
 * @brief Application rules (vdm.app_rule): declarations, checks and where a rule places a
 *        window right now. Pure, unit-tested.
 */

#include "core/DesktopModel.hpp"
#include "core/DesktopsConfig.hpp"
#include "core/MonitorConfig.hpp"
#include "core/WorkspaceScheme.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace VDM {

/** @brief Where on the desktop a rule (or vdm.exec) puts a window. */
struct SAppTarget {
    enum class eKind {
        Focused, ///< the output with keyboard focus (no target given)
        Slot,    ///< the slot using lane `slot`
        Output,  ///< a declared output name or a connector
        Group,   ///< the first slot of a group
    } kind = eKind::Focused;
    int slot = 0;
    std::string name; ///< output or group

    bool operator==(const SAppTarget &) const = default;
};

/** @brief vdm.app_rule(spec). */
struct SAppRule {
    std::string name;                                       ///< given, or "rule <n>"
    std::vector<std::pair<std::string, std::string>> match; ///< Hyprland match property, value
    int desktop = 1;
    SAppTarget target;
    bool follow = false;
    bool sticky = false; ///< v0.11: makes matching windows sticky; no desktop, target or follow.

    bool operator==(const SAppRule &) const = default;
};

/**
 * @brief Checks a new rule against the earlier ones and the settings declared so far.
 *
 * Match keys are checked by the caller (they are Hyprland's). Problems: a name already used,
 * no match, a desktop outside 1..max (not checked for a sticky rule, which has none), a slot
 * outside 0..max_slots-1, an output that is not
 * declared, an empty group name.
 *
 * @param outputs Output declarations so far: an output target must name one of them, or look
 *        like a connector (it contains a '-').
 * @return One message per problem.
 */
std::vector<std::string> validateAppRule(const SAppRule &rule, const std::vector<SAppRule> &earlier,
                                         const std::vector<SOutputDecl> &outputs,
                                         const SDesktopsConfig &desktops);

/** @brief Where a target places a window now. */
struct SPlacement {
    Scheme::WorkspaceId workspace = 0;
    std::string connector;
    int desktop = 0;              ///< desktop of the workspace (1 on a static slot)
    bool fallback = false;        ///< the target was missing: first managed slot instead
    bool desktopFallback = false; ///< the desktop does not exist yet: the last one instead
};

/**
 * @brief Resolves @p desktop on @p target with the current slots.
 *
 * @param declared declaration name → connector of the outputs of the active profile.
 * @param focused connector of the output with keyboard focus.
 * A desktop between count() and max falls back to the last desktop (desktopFallback).
 *
 * @return nullopt for a desktop outside 1..max, no managed slot at all, or a Focused target
 *         whose output is not managed (Hyprland then places the window itself).
 */
std::optional<SPlacement>
resolvePlacement(int desktop, const SAppTarget &target, const CDesktopModel &model,
                 const std::vector<std::pair<std::string, std::string>> &declared,
                 const std::optional<std::string> &focused);

/** @brief Human-readable target: "focused output", "slot 0", "output laptop", "group work". */
std::string describeTarget(const SAppTarget &target);

} // namespace VDM
