#pragma once

/**
 * @file Selection.hpp
 * @brief Choosing a profile for the connected displays and planning every output. Pure.
 */

#include "core/Identity.hpp"
#include "core/MonitorConfig.hpp"

#include <optional>
#include <string>
#include <vector>

namespace VDM {

/** @brief How the profile was chosen. */
enum class eMatchKind { Exact, Partial, Fallback };

std::string_view matchKindName(eMatchKind kind);

/** @brief Settings the plugin gives one connected output. */
struct SOutputPlan {
    std::string connector;
    std::optional<std::string> declaration; ///< nullopt: unknown display
    bool extra = false;                     ///< not an output of the selected profile
    bool enabled = true;
    std::string mode = "preferred";
    double scale = 0; ///< 0: auto
    int transform = 0;
    std::optional<int> vrr;
    SPosition position;
    std::optional<std::string> mirrorOf; ///< connector it mirrors
    // Desktop placement (meaningful for enabled, non-mirroring outputs).
    std::string group = "main"; ///< empty: static
    bool isStatic = false;
};

/** @brief The selected profile and the plan for every connected output. */
struct SSelection {
    std::optional<std::string> profile; ///< nullopt in fallback
    eMatchKind kind = eMatchKind::Fallback;
    bool forced = false;
    std::vector<SOutputPlan> outputs; ///< slot order first (enabled, non-mirroring), then the rest
    std::vector<std::string> warnings;
    /// The lid output's connector, turned off because the lid is closed.
    std::optional<std::string> lidOff;

    /** @brief Connectors of the slots, in slot order. */
    std::vector<std::string> slotConnectors() const;
};

/** @brief Logical size of an output with a given mode, scale and transform. */
struct SSize {
    double w = 0, h = 0;
};
SSize logicalSize(const SConnectedOutput &output, std::string_view mode, double scale,
                  int transform);

/** @brief The connected set and the profiles as selection sees them with the lid closed. */
struct SLidReduction {
    std::vector<SConnectedOutput> connected;
    std::vector<SProfileDecl> profiles;
    std::optional<std::string> connector;   ///< The lid output's, when it was left out.
    std::optional<std::string> declaration; ///< Its declaration name.
};

/**
 * @brief With the lid closed (docs/design.md, Lid): when the output declared with lid = true
 *        is connected together with another display, it leaves the connected set and every
 *        profile; profiles left without outputs are dropped, mirrors of it become normal
 *        outputs. Otherwise everything stays as it is (connector unset).
 */
SLidReduction reduceForClosedLid(const std::vector<SConnectedOutput> &connected,
                                 const std::vector<SOutputDecl> &outputs,
                                 const std::vector<SProfileDecl> &profiles);

/**
 * @brief Chooses the profile for the connected displays and plans every output.
 *
 * Exact match first (all profile outputs connected, nothing else), in declaration order; then
 * the partial match with the most profile outputs (ties: first declared); otherwise fallback,
 * where every display is an extra output handled by @p defaults.extra. A profile with an
 * output not connected is never chosen. Deterministic.
 *
 * @param forced when set and applicable, this profile is used instead of the automatic choice.
 * @param lidClosed the lid is closed: selection runs on reduceForClosedLid(), and the lid
 *        output, when left out, is planned disabled at the end (lidOff).
 */
SSelection selectProfile(const std::vector<SConnectedOutput> &connected,
                         const std::vector<SOutputDecl> &outputs,
                         const std::vector<SProfileDecl> &profiles, const SDefaultsConfig &defaults,
                         const std::optional<std::string> &forced = std::nullopt,
                         bool lidClosed = false);

/**
 * @brief Names of the declared profiles that can be used now: every output they list is
 *        connected. These are the profiles `vdctl profile <name>` accepts.
 */
std::vector<std::string> applicableProfiles(const std::vector<SConnectedOutput> &connected,
                                            const std::vector<SOutputDecl> &outputs,
                                            const std::vector<SProfileDecl> &profiles,
                                            bool lidClosed = false);

} // namespace VDM
