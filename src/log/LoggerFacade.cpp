#include "log/LoggerFacade.hpp"

#include <hyprland/src/debug/log/Logger.hpp>

#include <string>

namespace AppLog {

namespace {

Hyprutils::CLI::eLogLevel toHyprland(LogLevel level) {
    switch (level) {
    case LogLevel::Trace:
        return Hyprutils::CLI::LOG_TRACE;
    case LogLevel::Info:
        return Hyprutils::CLI::LOG_DEBUG; // Hyprland has no separate info level
    case LogLevel::Warn:
        return Hyprutils::CLI::LOG_WARN;
    case LogLevel::Error:
        return Hyprutils::CLI::LOG_ERR;
    }
    return Hyprutils::CLI::LOG_DEBUG;
}

} // namespace

void log(LogLevel level, std::string_view msg) {
    if (!Log::logger)
        return;
    std::string line = "[vdm] ";
    line += msg;
    Log::logger->log(toHyprland(level), line);
}

} // namespace AppLog
