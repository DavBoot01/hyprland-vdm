#pragma once

/**
 * @file Identity.hpp
 * @brief Which declared output each connected display is. Pure, unit-tested.
 */

#include "core/MonitorConfig.hpp"

#include <optional>
#include <string>
#include <vector>

namespace VDM {

/** @brief A connected display as Hyprland reports it. */
struct SConnectedOutput {
    std::string connector;                       ///< e.g. "DP-3"
    std::string make, model, serial;
    int preferredWidth = 0, preferredHeight = 0; ///< Pixels of the preferred mode, 0 if unknown.
};

/** @brief Result of the identity resolution. */
struct SIdentities {
    /** @brief connector → declaration name, for every recognised output. */
    std::vector<std::pair<std::string, std::string>> matches;
    /** @brief Warnings: ties between declarations, twins sharing a declaration. */
    std::vector<std::string> warnings;

    /** @brief Declaration name of @p connector, or nullopt for an unknown display. */
    std::optional<std::string> declarationOf(std::string_view connector) const;
    /** @brief Connector recognised as @p declaration, or nullopt if not connected. */
    std::optional<std::string> connectorOf(std::string_view declaration) const;
};

/**
 * @brief Whether @p declaration selects @p output: same connector, or every EDID field it
 *        gives equal to the output's (exact, case-sensitive, surrounding spaces ignored).
 */
bool selects(const SOutputDecl &declaration, const SConnectedOutput &output);

/** @brief Rank of a declaration: connector 4, then the number of EDID fields given. */
int specificity(const SOutputDecl &declaration);

/** @brief A Lua string literal: quotes and backslashes escaped, newlines as \n. */
std::string luaQuote(std::string_view text);

/**
 * @brief A ready-to-paste `vdm.output(...)` line for @p output: EDID selector with the
 *        non-empty fields, or connector selector when make, model and serial are all empty.
 *        Named @p name, else after the connector ("dp_3").
 */
std::string identifyLine(const SConnectedOutput &output, const std::optional<std::string> &name);

/**
 * @brief The physical display, as homes remember it (docs/design.md, Docking): its
 *        declaration name when it has one, else make, model and serial when the serial is
 *        known (the same model without a serial would not tell two displays apart), else
 *        the connector.
 */
std::string displayIdentity(const SConnectedOutput &output,
                            const std::optional<std::string> &declaration);

/**
 * @brief Matches connected outputs to declarations.
 *
 * Each output takes the most specific declaration that selects it (ties: the first declared,
 * with a warning). When several outputs take the same declaration, the one whose connector
 * comes first in natural order keeps it and the others are unknown, with a warning.
 */
SIdentities resolveIdentities(const std::vector<SConnectedOutput> &connected,
                              const std::vector<SOutputDecl> &declarations);

} // namespace VDM
