#pragma once

/**
 * @file Queries.hpp
 * @brief vdstatus and vdwindows: snapshots of the plugin state for clients.
 */

#include "core/Result.hpp"

#include <nlohmann/json.hpp>
#include <optional>
#include <string>

namespace VDM::Queries {

/** @brief Version of the client interface: "api" in queries, "v" in events. */
inline constexpr int API_VERSION = 1;

/** @brief vdstatus: desktops, groups, slots with geometry, reserved range, profile. */
nlohmann::json status();

/**
 * @brief vdwindows: for desktop @p desktop (all if nullopt), every slot's workspace with its
 *        windows, positions relative to the output.
 *
 * Errors: unknown desktop (not_found).
 */
Result<nlohmann::json> windows(std::optional<int> desktop);

/** @brief vdprofile: connected displays with identity, plan and slot, and the profile. */
nlohmann::json profile();

/** @brief vdprofile identify: one ready-to-paste vdm.output line per connected display. */
std::string identify();

/**
 * @brief vdrules: every application rule with its match, desktop, target and where it places
 *        windows now (workspace and output, or null when suspended).
 */
nlohmann::json rules();

/**
 * @brief vdsession: the session file, when it was written, how the plugin started, and the
 *        places waiting for a window with the workspace each would use now. persist off: null.
 */
nlohmann::json session();

/** @brief Human-readable form of session(). */
std::string sessionText(const nlohmann::json &session);

/** @brief Human-readable form of rules(). */
std::string rulesText(const nlohmann::json &rules);

/** @brief Human-readable form of profile(). */
std::string profileText(const nlohmann::json &profile);

/** @brief Human-readable form of status(). */
std::string statusText(const nlohmann::json &status);

/** @brief Human-readable form of windows(). */
std::string windowsText(const nlohmann::json &windows);

} // namespace VDM::Queries
