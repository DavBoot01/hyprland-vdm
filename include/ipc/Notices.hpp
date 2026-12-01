#pragma once

/**
 * @file Notices.hpp
 * @brief User-facing notifications: Hyprland notifications and/or vdm.notice events.
 */

#include "core/DesktopsConfig.hpp"

#include <string>
#include <string_view>

namespace VDM::Notices {

enum class eLevel { Info, Warn, Error };

/** @brief Where notifications go (vdm.defaults{ notify_via }). */
void configure(eNotifyVia via);

/**
 * @brief Notifies the user, logs the message, and posts vdm.notice when configured.
 *
 * @p code is stable ("rule_conflict", "desktops_removed", …) so that clients can filter
 * or translate it. Warnings and errors with the same code and message are notified at most
 * once every 10 seconds (they are always logged).
 */
void notify(eLevel level, std::string_view code, const std::string &message);

/** @brief Forgets the rate-limit history: called on load. */
void reset();

} // namespace VDM::Notices
