#pragma once

/**
 * @file MonitorConfig.hpp
 * @brief Output and profile declarations (vdm.output, vdm.profile) and their checks. Pure.
 *
 * Checks run when a declaration is made, against what was declared before it, so that
 * Hyprland can show the errors in its configuration overlay: outputs must be declared before
 * the profiles that use them.
 */

#include "core/DesktopsConfig.hpp"

#include <optional>
#include <string>
#include <vector>

namespace VDM {

/** @brief Logical position "XxY". */
struct SPosition {
    int x = 0, y = 0;
    bool operator==(const SPosition &) const = default;
};

/** @brief vdm.output(name, spec). */
struct SOutputDecl {
    std::string name;
    // Selector: EDID fields (any combination) or connector, never both.
    std::optional<std::string> make, model, serial, connector;
    std::string mode = "preferred";
    double scale = 0; ///< 0: auto
    int transform = 0;
    std::optional<int> vrr;
    std::optional<eBinding> binding; ///< nullopt: desktops.binding
    std::optional<int> lane;         ///< required with binding = output
    bool lid = false;                ///< The laptop panel: left out while the lid is closed.

    bool usesEdid() const { return make || model || serial; }
    bool operator==(const SOutputDecl &) const = default;
};

/** @brief One entry of vdm.profile{ outputs = { … } }. */
struct SProfileEntry {
    std::string output;
    std::optional<SPosition> position; ///< nullopt: auto (right of the previous entries)
    bool disabled = false;
    std::optional<std::string> mode;
    std::optional<double> scale; ///< 0: auto
    std::optional<int> transform;
    std::optional<int> vrr;
    std::optional<std::string> mirrorOf;
    std::string group = "main";
    bool isStatic = false;

    bool operator==(const SProfileEntry &) const = default;
};

/** @brief vdm.profile(name, spec). */
struct SProfileDecl {
    std::string name;
    std::vector<SProfileEntry> outputs;
    std::optional<SExtraPolicy> extra; ///< nullopt: defaults.extra

    bool operator==(const SProfileDecl &) const = default;
};

/** @brief Whether @p mode is "preferred", "highres", "highrr", "WxH" or "WxH@R". */
bool isValidMode(std::string_view mode);

/** @brief Parses "XxY"; nullopt if malformed. */
std::optional<SPosition> parsePosition(std::string_view text);

/**
 * @brief Checks a new output declaration against the earlier ones and the desktop settings.
 * @return One message per problem.
 */
std::vector<std::string> validateOutput(const SOutputDecl &output,
                                        const std::vector<SOutputDecl> &earlier,
                                        const SDesktopsConfig &desktops);

/**
 * @brief Checks output lanes against desktop settings declared after the outputs.
 * @return One message per output whose lane no longer fits.
 */
std::vector<std::string> validateLanes(const std::vector<SOutputDecl> &outputs,
                                       const SDesktopsConfig &desktops);

/**
 * @brief Checks a new profile against the declared outputs and the earlier profiles.
 * @return One message per problem.
 */
std::vector<std::string> validateProfile(const SProfileDecl &profile,
                                         const std::vector<SOutputDecl> &outputs,
                                         const std::vector<SProfileDecl> &earlier);

} // namespace VDM
