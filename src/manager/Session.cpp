/**
 * @file Session.cpp
 * @brief The manager's session: what it writes, when, and whether it may (docs/design.md,
 *        Sessions).
 */

#include "manager/VirtualDesktopManager.hpp"

#include "globals.hpp"
#include "ipc/Notices.hpp"
#include "log/LoggerFacade.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>

namespace VDM {

namespace {

/** @brief Writes this long after the last change. */
constexpr int SESSION_DELAY_MS = 1000;

std::int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

void CVirtualDesktopManager::checkSession() {
    if (!m_defaults.persist) {
        if (m_sessionWritable)
            AppLog::logInfo("session: persist is off, the file is left as it is");
        m_sessionWritable = false;
        m_sessionPath.clear();
        m_sessionChecked = false; // turned on again: look at the file again
        return;
    }
    if (m_sessionChecked)
        return;
    m_sessionChecked = true;
    m_sessionPath = Session::defaultPath(std::getenv("XDG_STATE_HOME"), std::getenv("HOME"));
    if (m_sessionPath.empty()) {
        AppLog::logWarn("session: neither XDG_STATE_HOME nor HOME is set, nothing is kept");
        return;
    }
    if (!m_sessionTimer)
        m_sessionTimer = m_hypr->makeTimer([this] { writeSession(); });

    const auto text = Session::read(m_sessionPath);
    if (!text) {
        Notices::notify(Notices::eLevel::Warn, "session_ignored",
                        std::format("session not read: {}", text.error()));
        m_sessionWritable = true;
        return;
    }
    if (!*text) {
        AppLog::logInfo(std::format("session: no file yet at {}", m_sessionPath.string()));
        m_sessionWritable = true;
        return;
    }
    auto session = Session::fromJson(**text);
    if (!session) {
        Session::setAside(m_sessionPath);
        Notices::notify(Notices::eLevel::Warn, "session_ignored",
                        std::format("session file not usable ({}): set aside as {}.bad",
                                    session.error(), m_sessionPath.filename().string()));
        m_sessionWritable = true;
        return;
    }

    const char *runtime = std::getenv("XDG_RUNTIME_DIR");
    const std::filesystem::path runtimeDir = runtime ? runtime : "";
    m_sessionOrigin = Session::ownership(
        session->instance, m_hypr->instanceSignature(),
        [&](std::string_view s) { return Session::instanceRunning(runtimeDir, s); });
    if (m_sessionOrigin == Session::eOwnership::Other) {
        Notices::notify(Notices::eLevel::Warn, "session_ignored",
                        std::format("session file in use by another Hyprland instance ({}): "
                                    "not read and not written",
                                    session->instance));
        m_sessionWritable = false;
        return;
    }
    AppLog::logInfo(std::format("session: read {} ({})", m_sessionPath.string(),
                                m_sessionOrigin == Session::eOwnership::Reload ? "plugin reload"
                                                                               : "restart"));
    m_loadedSession = std::move(*session);
    m_sessionWritable = true;
}

void CVirtualDesktopManager::scheduleSessionWrite() {
    if (m_sessionWritable && m_sessionTimer && m_configApplied)
        m_hypr->armTimer(m_sessionTimer, SESSION_DELAY_MS);
}

SSession CVirtualDesktopManager::sessionSnapshot() const {
    SSession s;
    s.instance = m_hypr->instanceSignature();
    s.plugin = PLUGIN_VERSION;
    s.count = m_model.count();
    s.names = m_model.runtimeNames();
    for (const auto &group : m_model.groups())
        s.groups.push_back({group, m_model.activeDesktop(group), m_model.previousDesktop(group)});
    s.forcedProfile = m_forcedProfile;
    s.lidClosed = m_lidOverride;
    for (const auto &[address, home] : m_homes.entries())
        s.homes.emplace(address, home);

    // Places: every window on a workspace of a managed slot, most recently focused first.
    for (const auto *slot : m_model.managedSlots()) {
        const auto known = m_identities.find(slot->connector);
        const auto identity = known != m_identities.end() ? known->second : slot->connector;
        const auto rect = outputRect(slot->connector);
        const int last = slot->isStatic ? 1 : m_model.count();
        for (int desktop = 1; desktop <= last; ++desktop) {
            for (const auto &address :
                 m_hypr->getWindowsOnWorkspace(m_model.workspaceId(desktop, *slot))) {
                const auto info = m_hypr->getWindow(address);
                if (!info)
                    continue;
                SPlace place;
                place.appClass = info->initialClass.empty() ? info->appClass : info->initialClass;
                place.initialTitle = info->initialTitle;
                place.desktop = desktop;
                place.identity = identity;
                place.isStatic = slot->isStatic;
                place.fullscreen = info->fullscreen;
                place.focus = info->focus;
                if (info->floating && rect)
                    place.floating = SRect{info->x - rect->x, info->y - rect->y, info->w, info->h};
                s.places.push_back(std::move(place));
            }
        }
    }
    std::ranges::stable_sort(s.places, {}, [](const SPlace &p) {
        return p.focus < 0 ? std::numeric_limits<int>::max() : p.focus;
    });
    // Places not taken yet stay for a later window, also across further restarts.
    s.places.insert(s.places.end(), m_pendingPlaces.begin(), m_pendingPlaces.end());
    return s;
}

void CVirtualDesktopManager::writeSession(bool force) {
    if (!m_sessionWritable || m_sessionPath.empty() || !m_configApplied || !m_hypr)
        return;
    auto snapshot = sessionSnapshot();
    const auto content = Session::toJson(snapshot); // saved_at is 0 here: compared as is
    if (!force && content == m_sessionWritten)
        return;
    snapshot.savedAt = nowMs();
    if (const auto written = Session::writeAtomic(m_sessionPath, Session::toJson(snapshot));
        !written) {
        Notices::notify(Notices::eLevel::Error, "session_not_written", written.error());
        return;
    }
    m_sessionWritten = content;
    AppLog::logTrace(std::format("session: written ({} places)", snapshot.places.size()));
}

} // namespace VDM
