/**
 * @file Session.cpp
 * @brief The manager's session: what it writes, when, and whether it may (docs/design.md,
 *        Sessions).
 */

#include "manager/VirtualDesktopManager.hpp"

#include "globals.hpp"
#include "ipc/Events.hpp"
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
    // Persist turned on at runtime, with the desktops already set up: nothing to restore.
    if (m_model.slots().empty())
        m_loadedSession = std::move(*session);
    m_sessionWritable = true;
}

void CVirtualDesktopManager::restoreSessionChoices() {
    const auto &s = *m_loadedSession;
    if (s.lidClosed && hasLidOutput()) {
        m_lidOverride = s.lidClosed;
        m_lidReported = lidClosed();
    }
    // Selection drops it if it does not apply to the displays connected now.
    if (s.forcedProfile && std::ranges::any_of(m_profileDecls, [&](const auto &p) {
            return p.name == *s.forcedProfile;
        }))
        m_forcedProfile = s.forcedProfile;
}

void CVirtualDesktopManager::restoreSessionDesktops() {
    const auto plan =
        Session::planDesktops(*m_loadedSession, m_model.count(), m_model.minCount(),
                              m_model.maxCount(), m_model.config().variable(), m_model.groups());
    if (m_model.config().variable())
        m_model.setCount(plan.count);
    m_model.restoreRuntimeNames(plan.names);
    m_sessionGroups = plan.groups;
}

void CVirtualDesktopManager::finishSessionRestore() {
    auto session = std::move(*m_loadedSession);
    m_loadedSession.reset();
    const bool reload = m_sessionOrigin == Session::eOwnership::Reload;

    // After a restart every output shows desktop 1: the groups go back to their desktops.
    // After a plugin reload what the outputs show was adopted and is what the user sees now:
    // only the previous desktop, which adoption cannot see, comes from the session.
    for (const auto &g : std::exchange(m_sessionGroups, {})) {
        if (!reload) {
            m_model.setActiveDesktop(g.name, g.active);
            m_groupsToShow.push_back(g.name);
        }
        m_model.setPreviousDesktop(g.name, g.previous);
    }

    // After a plugin reload the windows are the same: homes of those still on the lane they
    // were merged into come back. After a restart the windows are new: their places wait.
    size_t homes = 0;
    if (reload && m_defaults.restore) {
        for (const auto &[address, home] : session.homes) {
            const auto info = m_hypr->getWindow(address);
            const auto location =
                info && !info->special ? m_model.locate(info->workspace) : std::nullopt;
            if (location && location->lane == home.lane) {
                m_homes.record(address, home);
                ++homes;
            }
        }
    }
    m_pendingPlaces = std::move(session.pending);
    if (!reload)
        m_pendingPlaces.insert(m_pendingPlaces.begin(), session.places.begin(),
                               session.places.end());

    const auto kind = reload ? "reload" : "restart";
    AppLog::logInfo(std::format("session restored ({}): {} desktops, {} home(s), {} place(s) "
                                "waiting",
                                kind, m_model.count(), homes, m_pendingPlaces.size()));
    Events::post("session", {{"restored", kind}, {"pending", m_pendingPlaces.size()}});
    if (m_defaults.notify && !reload) {
        const auto groups = m_model.groups();
        const auto main = std::ranges::find(groups, "main") != groups.end()
                              ? std::string("main")
                              : (groups.empty() ? std::string() : groups.front());
        auto message = std::format("Session restored: desktop {}",
                                   main.empty() ? 1 : m_model.activeDesktop(main));
        if (!m_pendingPlaces.empty())
            message += std::format(", {} window{} waiting for {} place", m_pendingPlaces.size(),
                                   m_pendingPlaces.size() == 1 ? "" : "s",
                                   m_pendingPlaces.size() == 1 ? "its" : "their");
        Notices::notify(Notices::eLevel::Info, "session_restored", message);
    }
}

void CVirtualDesktopManager::showGroups() {
    for (const auto &group : std::exchange(m_groupsToShow, {}))
        (void)switchDesktop(SDesktopTarget::desktop(m_model.activeDesktop(group)), group,
                            std::nullopt);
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
    s.pending = m_pendingPlaces;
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
