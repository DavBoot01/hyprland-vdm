#pragma once

/**
 * @file Capture.hpp
 * @brief The profile for the displays as they are now (docs/design.md, Capturing a layout).
 *        Pure, unit-tested.
 */

#include "core/Identity.hpp"
#include "core/MonitorConfig.hpp"

#include <optional>
#include <string>
#include <vector>

namespace VDM {

/** @brief A connected display as Hyprland shows it now. */
struct SCapturedOutput {
    SConnectedOutput identity;            ///< Connector and EDID fields.
    bool enabled = true;
    int pixelWidth = 0, pixelHeight = 0;  ///< Of the current mode.
    double refresh = 0;                   ///< Hz, of the current mode.
    std::optional<double> preferredRefresh; ///< Hz, of the preferred mode, when known.
    double scale = 1;
    int transform = 0;
    bool vrr = false;                     ///< Adaptive sync active now.
    SPosition position;                   ///< Logical.
    std::optional<std::string> mirrorOf;  ///< Connector it mirrors.
};

/** @brief What the capture reads. */
struct SCaptureInput {
    std::string name;                     ///< Of the profile to print.
    std::vector<SCapturedOutput> outputs; ///< Every connected display.
    std::vector<SOutputDecl> declarations;
    std::vector<SProfileDecl> profiles;
    bool lidClosed = false;
};

/** @brief The text to paste, line by line, and the warnings it starts with. */
struct SCapture {
    std::vector<std::string> lines;    ///< Lua, comments included (warnings first).
    std::vector<std::string> warnings; ///< The same warnings, without the comment marker.

    std::string text() const;
};

/** @brief "WxH@R.RR", the mode as Hyprland lists it among the display's modes. */
std::string captureMode(int width, int height, double refresh);

/** @brief The shortest decimal form that reads back as @p scale. */
std::string captureScale(double scale);

/**
 * @brief Prints the declarations of the unknown displays and the profile @p input.name for
 *        the displays as they are: positions always, mode/scale/transform/vrr only where they
 *        differ from the declaration, disabled and mirroring outputs; slots from left to
 *        right. A profile of the same name keeps its groups, static outputs and extra policy.
 */
SCapture capture(const SCaptureInput &input);

} // namespace VDM
