#pragma once

/**
 * @file LoggerFacade.hpp
 * @brief Plugin logging, through Hyprland's own logger with the prefix "[vdm]".
 *
 * Messages land in the instance's hyprland.log, next to Hyprland's, so that every
 * Hyprland instance (including nested test instances) has its own plugin log.
 */

#include <string_view>

namespace AppLog {

enum class LogLevel { Trace, Info, Warn, Error };

/** @brief Writes @p msg at @p level. Trace lines appear only with Hyprland's trace logging. */
void log(LogLevel level, std::string_view msg);

inline void logTrace(std::string_view msg) { log(LogLevel::Trace, msg); }
inline void logInfo(std::string_view msg) { log(LogLevel::Info, msg); }
inline void logWarn(std::string_view msg) { log(LogLevel::Warn, msg); }
inline void logError(std::string_view msg) { log(LogLevel::Error, msg); }

} // namespace AppLog
