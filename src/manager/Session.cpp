/**
 * @file Session.cpp
 * @brief The manager's session: what it writes, when, and whether it may (docs/design.md,
 *        Sessions).
 */

#include "manager/VirtualDesktopManager.hpp"
#include "manager/ApplyingGuard.hpp"

#include "globals.hpp"
#include "ipc/Events.hpp"
#include "ipc/Notices.hpp"
#include "log/LoggerFacade.hpp"

#include "core/Geometry.hpp"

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
    m_model.restoreRuntimeProperties(plan.properties);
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
    // After a plugin reload the sticky windows are the same windows: sticky again.
    if (reload)
        for (const auto &address : session.sticky)
            setSticky(address, true, "session");
    auto pending = std::move(session.pending);
    if (!reload)
        pending.insert(pending.begin(), session.places.begin(), session.places.end());
    m_places = CPlaceBook(std::move(pending));

    const auto kind = reload ? "reload" : "restart";
    m_sessionRestored = kind;
    AppLog::logInfo(std::format("session restored ({}): {} desktops, {} home(s), {} place(s) "
                                "waiting",
                                kind, m_model.count(), homes, m_places.pending().size()));
    Events::post("session", {{"restored", kind}, {"pending", m_places.pending().size()}});
    if (m_defaults.notify && !reload) {
        const auto groups = m_model.groups();
        const auto main = std::ranges::find(groups, "main") != groups.end()
                              ? std::string("main")
                              : (groups.empty() ? std::string() : groups.front());
        auto message = std::format("Session restored: desktop {}",
                                   main.empty() ? 1 : m_model.activeDesktop(main));
        if (!m_places.empty())
            message += std::format(", {} window{} waiting for {} place", m_places.pending().size(),
                                   m_places.pending().size() == 1 ? "" : "s",
                                   m_places.pending().size() == 1 ? "its" : "their");
        Notices::notify(Notices::eLevel::Info, "session_restored", message);
    }
}

std::vector<SSlotIdentity> CVirtualDesktopManager::slotIdentities() const {
    std::vector<SSlotIdentity> slots;
    for (const auto *slot : m_model.managedSlots())
        if (const auto it = m_identities.find(slot->connector); it != m_identities.end())
            slots.push_back({slot, it->second});
    return slots;
}

void CVirtualDesktopManager::refreshPlaceRules(bool wiped, bool rebuild, bool remove) {
    if (!m_hypr)
        return;
    if (wiped)
        for (auto &r : m_placeRules)
            r.handle.reset(); // Hyprland dropped them on reload: not ours to remove
    std::vector<SInstalledPlaceRule> wanted;
    if (!remove && isReady()) {
        const auto slots = slotIdentities();
        for (auto &rule : m_places.rules()) {
            if (const auto scratchpad = scratchpadOfPlace(rule.place))
                wanted.push_back({std::move(rule), std::format("{} silent", *scratchpad), {}});
            else if (const auto target = resolvePlace(rule.place, m_model, slots))
                wanted.push_back({std::move(rule), std::format("{} silent", target->workspace), {}});
        }
    }
    const bool same = !wiped && !rebuild && wanted.size() == m_placeRules.size() &&
                      std::ranges::equal(wanted, m_placeRules, [](const auto &a, const auto &b) {
                          return a.workspace == b.workspace &&
                                 a.rule.appClass == b.rule.appClass &&
                                 a.rule.initialTitle == b.rule.initialTitle;
                      });
    if (same)
        return;
    // Rebuilt as a whole: the order (class rules, then title rules) is what makes a title win.
    for (const auto &r : m_placeRules)
        if (r.handle)
            m_hypr->removeWindowRule(r.handle);
    m_placeRules = std::move(wanted);
    for (auto &r : m_placeRules) {
        std::vector<std::pair<std::string, std::string>> match{
            {"initial_class", exactRegex(r.rule.appClass)}};
        if (r.rule.initialTitle)
            match.emplace_back("initial_title", exactRegex(*r.rule.initialTitle));
        if (auto handle = m_hypr->addWindowRule(match, r.workspace))
            r.handle = std::move(*handle);
        else
            AppLog::logWarn(std::format("place of {}: rule refused ({})", r.rule.appClass,
                                        handle.error()));
    }
}

void CVirtualDesktopManager::takePlace(const std::string &address) {
    const auto info = m_hypr->getWindow(address);
    // Special workspaces are not the plugin's, but for its scratchpads (where a place sends a
    // window that was in one).
    if (!info || (info->special && !parseScratchpadWorkspace(info->workspaceName)))
        return;
    // A window launched by vdm.exec goes where the launch said: its place waits for another.
    if (std::ranges::any_of(m_execPlacements, [&](const auto &p) {
            return m_hypr->windowMatchesRule(p.handle, address);
        }))
        return;
    const auto &cls = info->initialClass.empty() ? info->appClass : info->initialClass;
    auto place = m_places.take(cls, info->initialTitle);
    if (!place)
        return;
    m_placesTaken.push_back({address, std::move(*place)});
    // Inside Hyprland's map handler: move, resize and change rules on the next turn.
    if (m_pendingPlaceApply == 0)
        m_pendingPlaceApply = m_hypr->doLater([this] {
            m_pendingPlaceApply = 0;
            applyPlaces();
        });
}

void CVirtualDesktopManager::applyPlaces() {
    const auto slots = slotIdentities();
    CApplyingGuard applying(m_applying);
    for (const auto &[address, place] : std::exchange(m_placesTaken, {})) {
        const auto window = m_hypr->getWindow(address);
        // In a scratchpad: there, closed; how it looks is the user's window rules' business.
        if (const auto scratchpad = scratchpadOfPlace(place)) {
            if (window && window->workspaceName != *scratchpad &&
                !m_hypr->moveWindowToNamedWorkspace(address, *scratchpad))
                AppLog::logWarn(std::format("place: cannot move {} to {}", address, *scratchpad));
            else if (window)
                AppLog::logInfo(std::format("place: {} ({}) in {}", address, place.appClass,
                                            *scratchpad));
            continue;
        }
        const auto target = resolvePlace(place, m_model, slots);
        if (!window || !target)
            continue;
        // The rule placed it, unless another window of the same key took the rule's place a
        // moment before, or a later rule won.
        if (window->workspace != target->workspace &&
            !m_hypr->moveWindowToWorkspace(address, target->workspace)) {
            AppLog::logWarn(std::format("place: cannot move {} to {}", address, target->workspace));
            continue;
        }
        if (place.floating && window->floating)
            if (const auto to = outputRect(target->connector)) {
                const auto &f = *place.floating;
                const auto placed = placeOnOutput({0, 0, f.w, f.h}, *to, f.x, f.y);
                (void)m_hypr->setWindowGeometry(address, placed.x, placed.y, placed.w, placed.h);
            }
        if (place.fullscreen != 0) {
            const auto workspace = m_hypr->getWorkspaceInfo(target->workspace);
            if (workspace && !workspace->hasFullscreen)
                (void)m_hypr->setWindowFullscreen(address, place.fullscreen);
        }
        // Sticky again, on the desktop its display shows now.
        if (place.sticky)
            setSticky(address, true, "session");
        // Its display is not there: it waits on group main, and goes back when it returns.
        if (target->away && m_defaults.restore)
            m_homes.record(address, SHome{place.identity, target->lane, place.floating,
                                          place.fullscreen});
        AppLog::logInfo(std::format("place: {} ({}) on workspace {}{}", address, place.appClass,
                                    target->workspace, target->away ? ", its display is away" : ""));
    }
    refreshPlaceRules(false, false);
    Events::post("session", {{"restored", nullptr}, {"pending", m_places.pending().size()}});
    scheduleSessionWrite();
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
    s.properties = m_model.runtimeProperties();
    for (const auto &group : m_model.groups())
        s.groups.push_back({group, m_model.activeDesktop(group), m_model.previousDesktop(group)});
    s.forcedProfile = m_forcedProfile;
    s.lidClosed = m_lidOverride;
    for (const auto &[address, home] : m_homes.entries())
        s.homes.emplace(address, home);
    s.sticky.assign(m_sticky.begin(), m_sticky.end());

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
                place.sticky = m_sticky.contains(address);
                if (info->floating && rect)
                    place.floating = SRect{info->x - rect->x, info->y - rect->y, info->w, info->h};
                s.places.push_back(std::move(place));
            }
        }
    }
    // Windows in scratchpads: their desktop and scratchpad, and the display they were shown on.
    for (const auto &[ref, addresses] : scratchpadWindows()) {
        for (const auto &address : addresses) {
            const auto info = m_hypr->getWindow(address);
            if (!info)
                continue;
            SPlace place;
            place.appClass = info->initialClass.empty() ? info->appClass : info->initialClass;
            place.initialTitle = info->initialTitle;
            place.desktop = ref.desktop;
            const auto known = m_identities.find(info->monitor);
            place.identity = known != m_identities.end() ? known->second : info->monitor;
            place.focus = info->focus;
            place.scratchpad = ref.name;
            s.places.push_back(std::move(place));
        }
    }
    std::ranges::stable_sort(s.places, {}, [](const SPlace &p) {
        return p.focus < 0 ? std::numeric_limits<int>::max() : p.focus;
    });
    // Places not taken yet stay for a later window, also across further restarts.
    s.pending = m_places.pending();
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
    m_sessionSavedAt = snapshot.savedAt;
    AppLog::logTrace(std::format("session: written ({} places)", snapshot.places.size()));
}

Result<void> CVirtualDesktopManager::sessionAction(const std::string &action) {
    if (!m_defaults.persist)
        return fail(eErrorCode::NotApplicable, "sessions are off (vdm.defaults persist = false)");
    if (!m_sessionWritable)
        return fail(eErrorCode::NotApplicable,
                    "the session file belongs to another Hyprland instance or cannot be used");
    if (action == "forget") {
        const auto n = m_places.pending().size();
        m_places.clear();
        m_placesTaken.clear();
        refreshPlaceRules(false, false);
        AppLog::logInfo(std::format("session: {} place(s) forgotten", n));
        if (n != 0)
            Events::post("session", {{"restored", nullptr}, {"pending", 0}});
    } else if (action != "save") {
        return fail(eErrorCode::BadArgument,
                    std::format("session: '{}' is not save or forget", action));
    }
    writeSession(/*force=*/true);
    return {};
}

nlohmann::json CVirtualDesktopManager::sessionStatus() const {
    using nlohmann::json;
    if (!m_defaults.persist || m_sessionPath.empty())
        return json(nullptr);
    json pending = json::array();
    const auto slots = slotIdentities();
    for (const auto &p : m_places.pending()) {
        const auto target = isReady() ? resolvePlace(p, m_model, slots) : std::nullopt;
        pending.push_back({{"class", p.appClass},
                           {"title", p.initialTitle},
                           {"desktop", p.desktop},
                           {"display", p.identity},
                           {"workspace", target ? json(target->workspace) : json(nullptr)},
                           {"output", target ? json(target->connector) : json(nullptr)},
                           {"away", target && target->away}});
        if (p.scratchpad)
            pending.back()["scratchpad"] = *p.scratchpad;
        if (p.sticky)
            pending.back()["sticky"] = true;
    }
    return json{{"file", m_sessionPath.string()},
                {"writable", m_sessionWritable},
                {"saved_at", m_sessionSavedAt != 0 ? json(m_sessionSavedAt) : json(nullptr)},
                {"restored", m_sessionRestored ? json(*m_sessionRestored) : json(nullptr)},
                {"pending", pending}};
}

} // namespace VDM
