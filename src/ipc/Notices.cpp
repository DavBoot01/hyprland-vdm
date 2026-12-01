#include "ipc/Notices.hpp"

#include "hypr/HyprlandUtils.hpp"
#include "ipc/Events.hpp"
#include "log/LoggerFacade.hpp"

#include <chrono>
#include <format>
#include <map>

namespace VDM::Notices {

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto RATE_LIMIT = std::chrono::seconds(10);

eNotifyVia g_via = eNotifyVia::Hyprland;
std::map<std::string, Clock::time_point> g_lastShown;

std::string_view levelName(eLevel level) {
    switch (level) {
    case eLevel::Info:
        return "info";
    case eLevel::Warn:
        return "warn";
    case eLevel::Error:
        return "error";
    }
    return "info";
}

} // namespace

void configure(eNotifyVia via) {
    g_via = via;
}

void reset() {
    g_lastShown.clear();
    g_via = eNotifyVia::Hyprland;
}

void notify(eLevel level, std::string_view code, const std::string &message) {
    switch (level) {
    case eLevel::Info:
        AppLog::logInfo(message);
        break;
    case eLevel::Warn:
        AppLog::logWarn(message);
        break;
    case eLevel::Error:
        AppLog::logError(message);
        break;
    }

    if (level != eLevel::Info) {
        const auto key = std::format("{}\n{}", code, message);
        const auto now = Clock::now();
        if (const auto it = g_lastShown.find(key);
            it != g_lastShown.end() && now - it->second < RATE_LIMIT)
            return;
        g_lastShown[key] = now;
    }

    if (g_via != eNotifyVia::Events) {
        AppLog::logInfo(std::format("shown as a Hyprland notification ({})", code));
        const auto hyprLevel = level == eLevel::Info   ? CHyprlandUtils::NotificationLevel::Info
                               : level == eLevel::Warn ? CHyprlandUtils::NotificationLevel::Warn
                                                       : CHyprlandUtils::NotificationLevel::Error;
        CHyprlandUtils::get().notify(hyprLevel, message, 5000);
    }
    if (g_via != eNotifyVia::Hyprland)
        Events::post("notice", {{"level", levelName(level)}, {"code", code}, {"message", message}});
}

} // namespace VDM::Notices
