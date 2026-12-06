#include "hypr/HyprlandUtils.hpp"

#include "log/LoggerFacade.hpp"

/**
 * @file HyprlandUtils.cpp
 * @brief Implementation of the Hyprland façade.
 *
 * This file may include Hyprland internal headers and interact with internal
 * globals/types. Keep such usage confined here to reduce coupling in the rest
 * of the plugin.
 */

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/config/ConfigManager.hpp>
#include <hyprland/src/config/lua/ConfigManager.hpp>
#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/config/shared/monitor/MonitorRuleManager.hpp>
#include <hyprland/src/config/shared/monitor/Parser.hpp>
#include <hyprland/src/config/shared/workspace/WorkspaceRuleManager.hpp>
#include <hyprland/src/config/supplementary/propRefresher/PropRefresher.hpp>
#include <hyprland/src/desktop/history/WindowHistoryTracker.hpp>
#include <hyprland/src/desktop/rule/Engine.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRule.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/ViewQuery.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/view/Group.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowGroupMembership.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopTimer.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/state/workspace/PlacementController.hpp>
#include <hyprland/src/state/workspace/Resolver.hpp>
#include <hyprland/src/state/workspace/State.hpp>
#include <hyprland/src/workspace/RegularWorkspace.hpp>

#include <aquamarine/backend/Backend.hpp>
#include <aquamarine/input/Input.hpp>
#include <filesystem>
#include <map>
#include <fstream>

#include <algorithm>
#include <csignal>
#include <fcntl.h>
#include <random>
#include <unistd.h>
#include <aquamarine/backend/Backend.hpp>
#include <charconv>
#include <format>
#include <limits>
#include <string>
#include <unordered_map>

namespace VDM {

namespace {

using WorkspaceId = CHyprlandUtils::WorkspaceId;

// Monitor rules installed by the plugin (copies, to find and remove them again).
std::vector<Config::CMonitorRule> g_pluginMonitorRules;

/** @brief Removes the plugin's rules from Hyprland's list, newest first. */
bool removePluginMonitorRules() {
    auto &mgr = Config::monitorRuleMgr();
    if (!mgr)
        return false;
    auto &rules = mgr->allMut();
    bool removed = false;
    for (const auto &ours : g_pluginMonitorRules) {
        // Ours were appended: search from the end, remove one identical rule.
        for (auto it = rules.rbegin(); it != rules.rend(); ++it) {
            if (it->m_name == ours.m_name && it->compare(ours) == Config::COMPARISON_FULL_MATCH) {
                rules.erase(std::next(it).base());
                removed = true;
                break;
            }
        }
    }
    g_pluginMonitorRules.clear();
    return removed;
}

// True while the plugin replays a swipe to Hyprland: its own handlers stay out of the way.
bool g_replayingSwipe = false;

// Lua events registered by the plugin, by name.
std::unordered_map<std::string, SP<Event::CEventBus::CCustomEvent>> g_luaEvents;

// Workspace rules owned by the plugin, keyed by workspace id. Kept here rather than
// in the class so the public header stays free of Hyprland config internals.
std::unordered_map<WorkspaceId, SP<Config::CWorkspaceRule>> g_managedRules;

/** @brief Hyprland's Lua configuration manager, or nullptr (legacy config, shutdown). */
Config::Lua::CConfigManager *luaConfig() {
    auto &mgr = Config::mgr();
    if (!mgr || mgr->type() != Config::CONFIG_LUA)
        return nullptr;
    return dynamic_cast<Config::Lua::CConfigManager *>(mgr.get());
}

/** @brief Hyprland's workspace registry, or nullptr before/after compositor lifetime. */
State::Workspace::CState *workspaceState() {
    return State::Workspace::state().get();
}

/** @brief Hyprland's monitor registry, or nullptr before/after compositor lifetime. */
State::CMonitorStateTracker *monitorState() {
    return State::monitorState().get();
}

/** @brief Converts a plugin workspace id into Hyprland's numbered id (must be 1..UINT32_MAX). */
std::optional<Workspace::SWorkspaceNumberedID> toNumberedID(WorkspaceId id) {
    if (id < 1 ||
        id > static_cast<WorkspaceId>(std::numeric_limits<Workspace::WorkspaceIDContainer>::max()))
        return std::nullopt;
    return Workspace::SWorkspaceNumberedID{static_cast<Workspace::WorkspaceIDContainer>(id)};
}

/** @brief Plugin-facing id of a workspace: its number, or -1 for named/special workspaces. */
WorkspaceId toPluginID(const PHLWORKSPACE &workspace) {
    const auto numbered = workspace->numberedID();
    return numbered ? static_cast<WorkspaceId>(*numbered) : -1;
}

/** @brief Looks up a numbered workspace. */
PHLWORKSPACE findWorkspace(WorkspaceId id) {
    auto *state = workspaceState();
    const auto numbered = toNumberedID(id);
    if (!state || !numbered)
        return nullptr;
    return state->query().numbered(*numbered).run();
}

/** @brief Whether the monitor is a real, usable output (not a placeholder/fallback). */
bool isUsableMonitor(const PHLMONITOR &monitor) {
    return monitor && monitor->m_id >= 0 && !monitor->m_name.empty() &&
           !monitor->m_isUnsafeFallback;
}

/** @brief Focused monitor, falling back to the first usable one. */
PHLMONITOR focusedMonitor() {
    if (auto focus = Desktop::focusState(); focus) {
        if (auto monitor = focus->monitor(); isUsableMonitor(monitor))
            return monitor;
    }

    if (auto *state = monitorState()) {
        for (const auto &monitor : state->monitors()) {
            if (isUsableMonitor(monitor))
                return monitor;
        }
    }
    return nullptr;
}

bool isActiveOnAnyMonitor(const PHLWORKSPACE &workspace) {
    auto *state = monitorState();
    if (!state || !workspace)
        return false;

    return std::ranges::any_of(state->monitors(), [&](const PHLMONITOR &monitor) {
        return monitor && monitor->m_activeWorkspace == workspace;
    });
}

bool applyWorkspacePersistentFlag(const PHLWORKSPACE &workspace, bool persistent) {
    // Only regular (numbered/named) workspaces support persistence; special ones do not.
    const auto regular = dynamicPointerCast<Workspace::CRegularWorkspace>(workspace);
    if (!regular)
        return false;

    regular->setPersistent(persistent);
    return true;
}

/**
 * @brief Builds the final notification message by applying an optional prefix.
 *
 * If the prefix ends with whitespace, it is concatenated as-is; otherwise a
 * single space is inserted between prefix and message.
 */

std::string withOptionalPrefix(std::string_view prefix, std::string_view message) {
    if (prefix.empty())
        return std::string(message);

    // If the prefix already ends with whitespace, keep it as-is.
    if (!prefix.empty()) {
        const char last = prefix.back();
        if (last == ' ' || last == '\t')
            return std::string(prefix) + std::string(message);
    }

    return std::string(prefix) + " " + std::string(message);
}

/**
 * @brief Attempts to parse a numeric monitor id from a selector.
 * @param selector String containing a numeric id.
 * @return Parsed id or std::nullopt.
 */
std::optional<CHyprlandUtils::MonitorId> tryParseMonitorId(std::string_view selector) {
    if (selector.empty())
        return std::nullopt;

    // from_chars does not accept leading whitespace; keep behavior strict.
    CHyprlandUtils::MonitorId value = 0;
    const auto *begin = selector.data();
    const auto *end = selector.data() + selector.size();

    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec != std::errc() || ptr != end)
        return std::nullopt;

    return value;
}

/**
 * @brief Resolves a monitor by selector.
 *
 * Selector can be either a monitor name or a numeric id.
 */
PHLMONITOR getMonitorBySelector(std::string_view selector) {
    auto *state = monitorState();
    if (!state || selector.empty())
        return nullptr;

    // Try by name first.
    if (auto monByName = state->query().name(selector).run(); isUsableMonitor(monByName))
        return monByName;

    // Then try as numeric id.
    if (const auto id = tryParseMonitorId(selector); id.has_value()) {
        if (auto monById = state->query().id(static_cast<MONITORID>(*id)).run();
            isUsableMonitor(monById))
            return monById;
    }

    return nullptr;
}

/** @brief Fills a MonitorInfo snapshot. */
CHyprlandUtils::MonitorInfo makeMonitorInfo(const PHLMONITOR &monitor) {
    CHyprlandUtils::MonitorInfo info;
    info.id = monitor->m_id;
    info.name = monitor->m_name;
    info.description = monitor->m_description;
    info.width = static_cast<int32_t>(monitor->m_size.x);
    info.height = static_cast<int32_t>(monitor->m_size.y);
    info.refreshRate = monitor->m_refreshRate;
    info.x = static_cast<int32_t>(monitor->m_position.x);
    info.y = static_cast<int32_t>(monitor->m_position.y);
    info.scale = monitor->m_scale;
    info.transform = static_cast<int>(monitor->m_transform);
    info.reservedTop = monitor->m_reservedArea.top();
    info.reservedRight = monitor->m_reservedArea.right();
    info.reservedBottom = monitor->m_reservedArea.bottom();
    info.reservedLeft = monitor->m_reservedArea.left();

    if (const auto &active = monitor->m_activeWorkspace; active) {
        info.activeWorkspaceID = toPluginID(active);
        info.activeWorkspaceName = active->displayName();
    } else {
        info.activeWorkspaceID = -1;
        info.activeWorkspaceName = "";
    }

    if (auto *state = workspaceState()) {
        for (const auto &workspace : state->workspaces()) {
            if (workspace->monitorID() == monitor->m_id && workspace->numberedID())
                info.workspaces.push_back(toPluginID(workspace.lock()));
        }
    }
    return info;
}

/** @brief Fills a WorkspaceInfo snapshot. */
CHyprlandUtils::WorkspaceInfo makeWorkspaceInfo(const PHLWORKSPACE &workspace) {
    CHyprlandUtils::WorkspaceInfo info;
    info.id = toPluginID(workspace);
    info.name = workspace->displayName();
    info.monitorID = workspace->monitorID();

    const auto monitor = workspace->m_monitor.lock();
    info.monitorName = monitor ? monitor->m_name : "unknown";
    info.windowCount = workspace->getWindowCount();
    info.isActive = isActiveOnAnyMonitor(workspace);
    info.hasFullscreen =
        Fullscreen::controller() && Fullscreen::controller()->hasFullscreen(workspace);
    return info;
}

std::string windowAddress(const PHLWINDOW &window) {
    return std::format("0x{:x}", reinterpret_cast<uintptr_t>(window.get()));
}

PHLWINDOW findWindow(std::string_view address) {
    auto &views = Desktop::viewState();
    if (!views || address.empty())
        return nullptr;
    return views->query().selector(std::format("address:{}", address)).runWindow();
}

CHyprlandUtils::WindowInfo makeWindowInfo(const PHLWINDOW &w) {
    CHyprlandUtils::WindowInfo info;
    info.address = windowAddress(w);
    info.appClass = w->metadata().appID();
    info.title = w->metadata().title();
    info.initialClass = w->metadata().initialAppID();
    info.initialTitle = w->metadata().initialTitle();
    if (w->m_workspace) {
        info.workspace = toPluginID(w->m_workspace);
        info.special = w->m_workspace->type() == Workspace::eWorkspaceType::SPECIAL;
        info.workspaceName = w->m_workspace->addressableName();
    }
    if (const auto monitor = w->m_monitor.lock())
        info.monitor = monitor->m_name;
    const auto pos = w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL);
    const auto size = w->size(Desktop::View::IGeometric::GEOMETRIC_GOAL);
    info.x = pos.x;
    info.y = pos.y;
    info.w = size.x;
    info.h = size.y;
    info.floating = w->isFloating();
    info.pinned = (static_cast<uint32_t>(w->m_state) &
                   static_cast<uint32_t>(Desktop::View::WINDOW_STATE_PINNED)) != 0;
    if (Fullscreen::controller())
        info.fullscreen =
            static_cast<int>(Fullscreen::controller()->getFullscreenModes(w).internal);
    if (w->grouping().group()) {
        for (const auto &member : w->grouping().group()->windows())
            info.group.push_back(windowAddress(member.lock()));
    }
    if (const auto &history = Desktop::History::windowTracker(); history) {
        const auto &all = history->fullHistory();
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].lock() == w)
                info.focus = static_cast<int>(all.size() - i - 1);
    }
    return info;
}

} // namespace

CHyprlandUtils &CHyprlandUtils::get() {
    static CHyprlandUtils instance;
    return instance;
}

void CHyprlandUtils::initialize(HANDLE handle) {
    m_hHandle = handle;
}

bool CHyprlandUtils::isInitialized() const {
    return m_hHandle != nullptr;
}

void CHyprlandUtils::setNotificationPrefix(std::string_view prefix) {
    m_notificationPrefix = std::string(prefix);
}

std::string_view CHyprlandUtils::getNotificationPrefix() const {
    return m_notificationPrefix;
}

void CHyprlandUtils::setNotificationColors(std::optional<CHyprColor> info,
                                           std::optional<CHyprColor> warn,
                                           std::optional<CHyprColor> error) {
    m_infoColor = info;
    m_warnColor = warn;
    m_errorColor = error;
}

void CHyprlandUtils::notify(std::string_view message, const CHyprColor &color,
                            int durationMs) const {
    if (!m_hHandle)
        return;

    HyprlandAPI::addNotification(m_hHandle, withOptionalPrefix(m_notificationPrefix, message),
                                 color, durationMs);
}

void CHyprlandUtils::notify(NotificationLevel level, std::string_view message,
                            int durationMs) const {
    if (!m_hHandle)
        return;

    const std::optional<CHyprColor> *color = nullptr;
    switch (level) {
    case NotificationLevel::Info:
        color = &m_infoColor;
        break;
    case NotificationLevel::Warn:
        color = &m_warnColor;
        break;
    case NotificationLevel::Error:
        color = &m_errorColor;
        break;
    }

    if (!color || !color->has_value())
        return;

    HyprlandAPI::addNotification(m_hHandle, withOptionalPrefix(m_notificationPrefix, message),
                                 **color, durationMs);
}

CHyprlandUtils::WorkspaceId CHyprlandUtils::createWorkspace(std::optional<WorkspaceId> id,
                                                            std::string_view name, bool silent,
                                                            std::string_view monitorSelector,
                                                            bool persistent) {
    auto *state = workspaceState();
    if (!state || !m_hHandle)
        return -1;

    const WorkspaceId workspaceID = id.value_or(getNextAvailableWorkspaceID());
    const auto numbered = toNumberedID(workspaceID);
    if (!numbered) {
        AppLog::logError(std::format("Invalid workspace id {}", workspaceID));
        return -1;
    }

    if (findWorkspace(workspaceID)) {
        AppLog::logWarn(std::format("Workspace {} already exists", workspaceID));
        return -1;
    }

    const auto monitor =
        monitorSelector.empty() ? focusedMonitor() : getMonitorBySelector(monitorSelector);
    if (!monitor) {
        AppLog::logError(monitorSelector.empty()
                             ? std::string("No active monitor found")
                             : std::format("Monitor {} not found", monitorSelector));
        return -1;
    }

    // Hyprland only keeps weak references to workspaces: this local is the sole
    // strong reference until the workspace is made persistent or shown on a monitor.
    auto workspace = state->createNumbered(*numbered, monitor, std::string(name));
    if (!workspace) {
        AppLog::logError(std::format("Failed to create workspace {}", workspaceID));
        return -1;
    }

    if (persistent)
        applyWorkspacePersistentFlag(workspace, true);

    // Emits workspace.createdLate (IPC "createworkspace") now that setup is complete.
    workspace->ready();

    if (!silent)
        AppLog::logInfo(
            std::format("Created workspace {} ({})", workspaceID, workspace->displayName()));

    return workspaceID;
}

bool CHyprlandUtils::deleteWorkspace(WorkspaceId id) {
    if (!m_hHandle)
        return false;

    auto workspace = findWorkspace(id);
    if (!workspace) {
        AppLog::logWarn(std::format("Workspace {} not found", id));
        return false;
    }

    const int windowCount = workspace->getWindowCount();
    if (windowCount > 0) {
        AppLog::logWarn(
            std::format("Cannot delete workspace {} - contains {} windows", id, windowCount));
        return false;
    }

    if (isActiveOnAnyMonitor(workspace)) {
        AppLog::logWarn(std::format("Cannot delete active workspace {}", id));
        return false;
    }

    // Hyprland destroys a workspace once nothing holds a strong reference to it.
    // Dropping the persistence self-reference is what actually releases it.
    applyWorkspacePersistentFlag(workspace, false);

    AppLog::logInfo(std::format("Workspace {} marked for deletion", id));
    return true;
}

bool CHyprlandUtils::switchToWorkspace(WorkspaceId id) {
    const auto monitor = focusedMonitor();
    if (!monitor)
        return false;
    return switchToWorkspaceOnMonitor(id, monitor->m_name);
}

bool CHyprlandUtils::switchToWorkspaceOnMonitor(WorkspaceId workspaceID,
                                                std::string_view monitorSelector) {
    auto *state = workspaceState();
    if (!state || !m_hHandle)
        return false;

    const auto monitor = getMonitorBySelector(monitorSelector);
    if (!monitor)
        return false;

    auto workspace = findWorkspace(workspaceID);
    if (!workspace) {
        if (createWorkspace(workspaceID, "", /*silent=*/true, monitor->m_name) == -1)
            return false;
        workspace = findWorkspace(workspaceID);
        if (!workspace)
            return false;
    }

    if (monitor->m_activeWorkspace == workspace)
        return true;

    if (workspace->m_monitor.lock() != monitor) {
        if (auto &placement = State::Workspace::placementController(); placement)
            placement->moveWorkspaceToMonitor(workspace, monitor, /*noWarpCursor=*/true,
                                              /*carryFocus=*/false);
    }

    // Only steal focus if this monitor already had it.
    const auto focus = Desktop::focusState();
    const bool noFocus = !focus || focus->monitor() != monitor;
    monitor->changeWorkspace(workspace, /*internal=*/false, /*noMouseMove=*/true, noFocus);
    workspace->ready();
    return true;
}

bool CHyprlandUtils::moveWorkspaceToMonitor(WorkspaceId workspaceID,
                                            std::string_view monitorSelector, bool silent) {
    if (!m_hHandle)
        return false;

    auto workspace = findWorkspace(workspaceID);
    if (!workspace) {
        AppLog::logWarn(std::format("Workspace {} not found", workspaceID));
        return false;
    }

    auto monitor = getMonitorBySelector(monitorSelector);
    if (!monitor) {
        AppLog::logWarn(std::format("Monitor {} not found", monitorSelector));
        return false;
    }

    if (workspace->m_monitor.lock() == monitor)
        return true;

    auto &placement = State::Workspace::placementController();
    if (!placement)
        return false;

    placement->moveWorkspaceToMonitor(workspace, monitor, /*noWarpCursor=*/true,
                                      /*carryFocus=*/false);

    if (!silent)
        AppLog::logInfo(
            std::format("Moved workspace {} to monitor {}", workspaceID, monitor->m_name));

    return true;
}

bool CHyprlandUtils::renameWorkspace(WorkspaceId id, std::string_view newName) {
    if (!m_hHandle)
        return false;

    auto workspace = findWorkspace(id);
    if (!workspace) {
        AppLog::logWarn(std::format("Workspace {} not found", id));
        return false;
    }

    workspace->rename(std::string(newName));
    return true;
}

bool CHyprlandUtils::setWorkspacePersistent(WorkspaceId id, bool persistent) {
    return applyWorkspacePersistentFlag(findWorkspace(id), persistent);
}

namespace {

/** @brief The rule's property fields: those set in @p p, and none of the others. */
void applyProperties(Config::CWorkspaceRule &rule, const VDM::SDesktopProperties &p) {
    const auto gaps = [](const std::optional<VDM::SGaps> &g) -> std::optional<Config::CCssGapData> {
        if (!g)
            return std::nullopt;
        return Config::CCssGapData(g->top, g->right, g->bottom, g->left);
    };
    rule.m_layout = p.layout;
    rule.m_layoutopts = p.layoutOpts.value_or(std::map<std::string, std::string>{});
    rule.m_gapsIn = gaps(p.gapsIn);
    rule.m_gapsOut = gaps(p.gapsOut);
    rule.m_borderSize = p.borderSize ? std::optional<int64_t>(*p.borderSize) : std::nullopt;
    rule.m_noRounding = p.noRounding;
    rule.m_noShadow = p.noShadow;
    rule.m_decorate = p.decorate;
}

/** @brief Whether the rule's property fields are those of @p p. */
bool sameProperties(const Config::CWorkspaceRule &rule, const VDM::SDesktopProperties &p) {
    Config::CWorkspaceRule wanted;
    applyProperties(wanted, p);
    const auto sameGaps = [](const std::optional<Config::CCssGapData> &a,
                             const std::optional<Config::CCssGapData> &b) {
        if (a.has_value() != b.has_value())
            return false;
        return !a || (a->m_top == b->m_top && a->m_right == b->m_right &&
                      a->m_bottom == b->m_bottom && a->m_left == b->m_left);
    };
    return rule.m_layout == wanted.m_layout && rule.m_layoutopts == wanted.m_layoutopts &&
           sameGaps(rule.m_gapsIn, wanted.m_gapsIn) && sameGaps(rule.m_gapsOut, wanted.m_gapsOut) &&
           rule.m_borderSize == wanted.m_borderSize && rule.m_noRounding == wanted.m_noRounding &&
           rule.m_noShadow == wanted.m_noShadow && rule.m_decorate == wanted.m_decorate;
}

/** @brief Hyprland lays the workspaces out again and updates the windows' decorations. */
void refreshForProperties() {
    if (auto &refresher = Config::Supplementary::refresher())
        refresher->scheduleRefresh(Config::Supplementary::REFRESH_LAYOUTS |
                                   Config::Supplementary::REFRESH_WINDOW_STATES);
}

} // namespace

bool CHyprlandUtils::setManagedWorkspaceRule(WorkspaceId id, std::string_view monitorName,
                                             std::string_view defaultName,
                                             const VDM::SDesktopProperties &properties) {
    auto &ruleMgr = Config::workspaceRuleMgr();
    if (!ruleMgr || !toNumberedID(id) || monitorName.empty())
        return false;

    const auto apply = [&](Config::CWorkspaceRule &rule) {
        rule.m_monitor = std::string(monitorName);
        rule.m_isPersistent = true;
        if (!defaultName.empty())
            rule.m_defaultName = std::string(defaultName);
        if (!sameProperties(rule, properties)) {
            applyProperties(rule, properties);
            refreshForProperties();
        }
    };

    // Our rule survives until the next config reload, which clears all rules.
    if (const auto it = g_managedRules.find(id); it != g_managedRules.end() && it->second) {
        if (std::ranges::contains(ruleMgr->getAllWorkspaceRules(), it->second)) {
            apply(*it->second);
            it->second->setEnabled(true);
            return true;
        }
    }

    // Always add a separate rule (never replaceOrAdd): merging into a user rule for
    // the same workspace would make us mutate - and later disable - the user's rule.
    Config::CWorkspaceRule rule;
    rule.m_workspaceString = std::to_string(id);
    apply(rule);

    auto added = ruleMgr->add(std::move(rule));
    if (!added)
        return false;

    g_managedRules[id] = std::move(added);
    return true;
}

void CHyprlandUtils::releaseManagedWorkspaceRule(WorkspaceId id) {
    if (const auto it = g_managedRules.find(id); it != g_managedRules.end()) {
        if (it->second)
            it->second->setEnabled(false);
        g_managedRules.erase(it);
    }
    (void)setWorkspacePersistent(id, false);
}

std::vector<std::string> CHyprlandUtils::getWindowsOnWorkspace(WorkspaceId id) const {
    std::vector<std::string> addresses;
    auto &views = Desktop::viewState();
    if (!views)
        return addresses;
    for (const auto &window : views->windows()) {
        if (window && window->mapped() && window->m_workspace &&
            toPluginID(window->m_workspace) == id &&
            window->m_workspace->type() != Workspace::eWorkspaceType::SPECIAL)
            addresses.push_back(windowAddress(window));
    }
    return addresses;
}

void CHyprlandUtils::releaseManagedWorkspaceRules() {
    for (auto &[id, rule] : g_managedRules) {
        if (rule)
            rule->setEnabled(false);
        (void)setWorkspacePersistent(id, false);
    }
    g_managedRules.clear();
}

std::optional<CHyprlandUtils::WindowInfo>
CHyprlandUtils::getWindow(std::string_view address) const {
    const auto window = findWindow(address);
    if (!window)
        return std::nullopt;
    return makeWindowInfo(window);
}

std::optional<CHyprlandUtils::WindowInfo> CHyprlandUtils::getFocusedWindow() const {
    const auto focus = Desktop::focusState();
    if (!focus)
        return std::nullopt;
    const auto window = focus->window();
    if (!window || !window->mapped())
        return std::nullopt;
    return makeWindowInfo(window);
}

bool CHyprlandUtils::moveWindowToWorkspace(std::string_view address, WorkspaceId workspace) const {
    const auto window = findWindow(address);
    const auto target = findWorkspace(workspace);
    if (!window || !target)
        return false;
    return Config::Actions::moveToWorkspace(target, /*silent=*/true, window).has_value();
}

bool CHyprlandUtils::setWindowFullscreen(std::string_view address, int mode) const {
    const auto window = findWindow(address);
    if (!window || !Fullscreen::controller() || mode < 0 || mode > 2)
        return false;
    const auto fsMode = static_cast<Fullscreen::eFullscreenMode>(mode);
    Fullscreen::controller()->setFullscreenMode(window, fsMode, fsMode);
    return true;
}

bool CHyprlandUtils::setWindowPinned(std::string_view address, bool pinned) const {
    const auto window = findWindow(address);
    if (!window)
        return false;
    const auto action =
        pinned ? Config::Actions::TOGGLE_ACTION_ENABLE : Config::Actions::TOGGLE_ACTION_DISABLE;
    return Config::Actions::pinWindow(action, window).has_value();
}

bool CHyprlandUtils::setWindowGeometry(std::string_view address, double x, double y, double w,
                                       double h) const {
    const auto window = findWindow(address);
    if (!window)
        return false;
    const bool resized = Config::Actions::resize({w, h}, /*relative=*/false, window).has_value();
    const bool moved = Config::Actions::move({x, y}, /*relative=*/false, window).has_value();
    return resized && moved;
}

bool CHyprlandUtils::swapWindows(std::string_view a, std::string_view b) const {
    const auto first = findWindow(a);
    const auto second = findWindow(b);
    if (!first || !second || !g_layoutManager)
        return false;
    g_layoutManager->switchTargets(first->layoutTarget(), second->layoutTarget(), true);
    return true;
}

bool CHyprlandUtils::focusWindow(std::string_view address) const {
    const auto window = findWindow(address);
    if (!window)
        return false;
    return Config::Actions::focus(window).has_value();
}

std::vector<CHyprlandUtils::ConnectedOutput> CHyprlandUtils::getConnectedOutputs() const {
    std::vector<ConnectedOutput> out;
    auto *state = monitorState();
    if (!state)
        return out;
    for (const auto &monitor : state->allMonitors()) {
        if (!monitor || !monitor->m_output || monitor->m_isUnsafeFallback ||
            monitor->m_name.empty())
            continue;
        if (monitor->m_output->getBackend()->type() == Aquamarine::AQ_BACKEND_HEADLESS)
            continue;
        ConnectedOutput info;
        info.connector = monitor->m_name;
        info.make = monitor->m_output->make;
        info.model = monitor->m_output->model;
        info.serial = monitor->m_output->serial;
        if (const auto mode = monitor->m_output->preferredMode()) {
            info.preferredWidth = static_cast<int>(mode->pixelSize.x);
            info.preferredHeight = static_cast<int>(mode->pixelSize.y);
            if (mode->refreshRate > 0)
                info.preferredRefresh = mode->refreshRate / 1000.0;
        }
        info.enabled = monitor->m_enabled;
        info.pixelWidth = static_cast<int>(monitor->m_pixelSize.x);
        info.pixelHeight = static_cast<int>(monitor->m_pixelSize.y);
        info.refresh = monitor->m_refreshRate;
        // The shortest form of the float reads back as the same float in a rule.
        info.scale = std::stod(std::format("{}", monitor->m_scale));
        info.transform = static_cast<int>(monitor->m_transform);
        info.vrr = monitor->m_output->state && monitor->m_output->state->state().adaptiveSync;
        info.x = static_cast<int>(monitor->m_position.x);
        info.y = static_cast<int>(monitor->m_position.y);
        if (const auto mirrored = monitor->m_mirrorOf.lock())
            info.mirrorOf = mirrored->m_name;
        out.push_back(std::move(info));
    }
    return out;
}

std::vector<std::string>
CHyprlandUtils::setPluginMonitorRules(const std::vector<MonitorRuleSpec> &specs) const {
    std::vector<std::string> errors;
    auto &mgr = Config::monitorRuleMgr();
    if (!mgr)
        return errors;
    removePluginMonitorRules();
    for (const auto &spec : specs) {
        // Hyprland's own parser, so the rules equal what hl.monitor would produce.
        Config::CMonitorRuleParser parser(spec.connector);
        if (spec.disabled) {
            parser.setDisabled();
        } else {
            parser.parseMode(spec.mode);
            parser.parsePosition(std::format("{}x{}", spec.x, spec.y));
            parser.parseScale(spec.scale > 0 ? std::format("{}", spec.scale) : "auto");
            parser.parseTransform(std::to_string(spec.transform));
            if (spec.vrr)
                parser.parseVRR(std::to_string(*spec.vrr));
            if (spec.mirrorOf)
                parser.setMirror(*spec.mirrorOf);
        }
        if (const auto error = parser.getError()) {
            errors.push_back(std::format("monitor rule for {}: {}", spec.connector, *error));
            continue;
        }
        g_pluginMonitorRules.push_back(parser.rule());
        mgr->allMut().push_back(parser.rule());
    }
    scheduleMonitorReload();
    return errors;
}

void CHyprlandUtils::clearPluginMonitorRules() const {
    if (removePluginMonitorRules())
        scheduleMonitorReload();
}

void CHyprlandUtils::scheduleMonitorReload() const {
    auto &mgr = Config::monitorRuleMgr();
    if (!mgr)
        return;
    mgr->scheduleReload();
    // The reload runs before the next frame is rendered: with nothing changing on screen
    // (a display turned on again while the others are still) no frame would come.
    if (auto *state = monitorState(); state && g_pHyprRenderer)
        for (const auto &monitor : state->monitors())
            if (isUsableMonitor(monitor))
                g_pHyprRenderer->damageMonitor(monitor);
}

std::vector<CHyprlandUtils::UserWorkspaceRule> CHyprlandUtils::getUserWorkspaceRules() const {
    std::vector<UserWorkspaceRule> rules;
    auto &ruleMgr = Config::workspaceRuleMgr();
    if (!ruleMgr)
        return rules;
    for (const auto &rule : ruleMgr->getAllWorkspaceRules()) {
        if (!rule || !rule->isEnabled())
            continue;
        const bool ours = std::ranges::any_of(
            g_managedRules, [&](const auto &entry) { return entry.second == rule; });
        if (ours)
            continue;
        rules.push_back({.workspace = rule->m_workspaceString,
                         .monitor = rule->m_monitor,
                         .defaultName = rule->m_defaultName,
                         .persistent = rule->m_isPersistent.value_or(false)});
    }
    return rules;
}

CHyprSignalListener CHyprlandUtils::onConfigReloaded(std::function<void()> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.config.reloaded.listen(std::move(callback));
}

CHyprSignalListener CHyprlandUtils::onConfigPreReload(std::function<void()> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.config.preReload.listen(std::move(callback));
}

bool CHyprlandUtils::addLuaFunction(const std::string &name, int (*fn)(lua_State *)) const {
    return m_hHandle && HyprlandAPI::addLuaFunction(m_hHandle, "vdm", name, fn);
}

bool CHyprlandUtils::isParsingConfig() const {
    const auto *config = luaConfig();
    return config && !config->isDynamicParse();
}

void CHyprlandUtils::reportConfigError(std::string message) const {
    if (auto *config = luaConfig())
        config->addError(std::move(message));
}

std::vector<CHyprSignalListener>
CHyprlandUtils::onMonitorsChanged(std::function<void()> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return {};
    std::vector<CHyprSignalListener> listeners;
    listeners.push_back(bus->m_events.monitor.added.listen([callback](PHLMONITOR) { callback(); }));
    listeners.push_back(
        bus->m_events.monitor.removed.listen([callback](PHLMONITOR) { callback(); }));
    return listeners;
}

CHyprSignalListener CHyprlandUtils::onWorkspaceActivated(
    std::function<void(WorkspaceId, const std::string &)> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.workspace.active.listen([callback](PHLWORKSPACE workspace) {
        if (!workspace || !workspace->numberedID())
            return;
        const auto monitor = workspace->m_monitor.lock();
        callback(toPluginID(workspace), monitor ? monitor->m_name : std::string());
    });
}

std::vector<CHyprSignalListener>
CHyprlandUtils::onWindowsChanged(std::function<void(std::vector<WorkspaceId>)> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return {};
    const auto ids = [](const PHLWINDOW &window, const PHLWORKSPACE &other = nullptr) {
        std::vector<WorkspaceId> out;
        for (const auto &ws : {window ? window->m_workspace : nullptr, other})
            if (ws && ws->numberedID())
                out.push_back(toPluginID(ws));
        return out;
    };
    // When moveToWorkspace fires the window already has its new workspace: the one it left is
    // remembered here, per window, from the events before.
    auto last = std::make_shared<std::unordered_map<const void *, WorkspaceId>>();
    const auto remember = [last](const PHLWINDOW &win) {
        if (win && win->m_workspace && win->m_workspace->numberedID())
            (*last)[win.get()] = toPluginID(win->m_workspace);
    };
    if (auto &views = Desktop::viewState())
        for (const auto &window : views->windows())
            if (window && window->mapped())
                remember(window);
    std::vector<CHyprSignalListener> l;
    auto &w = bus->m_events.window;
    l.push_back(w.open.listen([=](PHLWINDOW win) {
        remember(win);
        callback(ids(win));
    }));
    l.push_back(w.close.listen([=](PHLWINDOW win) {
        last->erase(win.get());
        callback(ids(win));
    }));
    l.push_back(w.moveToWorkspace.listen([=](PHLWINDOW win, PHLWORKSPACE to) {
        auto out = ids(win, to);
        if (const auto it = last->find(win.get()); it != last->end())
            out.push_back(it->second);
        remember(win);
        callback(std::move(out));
    }));
    l.push_back(w.floating.listen([=](PHLWINDOW win) { callback(ids(win)); }));
    l.push_back(w.fullscreen.listen([=](PHLWINDOW win) { callback(ids(win)); }));
    l.push_back(w.updateState.listen(
        [=](PHLWINDOW win, const Desktop::View::SWindowStateUpdate &) { callback(ids(win)); }));
    l.push_back(bus->m_events.monitor.layoutChanged.listen([=] { callback({}); }));
    return l;
}

std::vector<CHyprSignalListener>
CHyprlandUtils::onOutputsPlugged(std::function<void(const std::string &)> connected,
                                 std::function<void(const std::string &)> disconnected) const {
    auto &bus = Event::bus();
    if (!bus)
        return {};
    std::vector<CHyprSignalListener> l;
    l.push_back(bus->m_events.monitor.newMon.listen([connected](PHLMONITOR m) {
        if (m && !m->m_isUnsafeFallback)
            connected(m->m_name);
    }));
    l.push_back(bus->m_events.monitor.destroyMon.listen([disconnected](PHLMONITOR m) {
        if (m && !m->m_isUnsafeFallback)
            disconnected(m->m_name);
    }));
    return l;
}

CHyprSignalListener CHyprlandUtils::onOutputLayoutChanged(std::function<void()> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.monitor.layoutChanged.listen(std::move(callback));
}

std::vector<CHyprSignalListener> CHyprlandUtils::onSwipe(SwipeHandlers handlers) const {
    auto &bus = Event::bus();
    if (!bus)
        return {};
    auto &swipe = bus->m_events.gesture.swipe;
    std::vector<CHyprSignalListener> l;
    l.push_back(swipe.begin.listen(
        [h = handlers](IPointer::SSwipeBeginEvent e, Event::SCallbackInfo &info) {
            if (!g_replayingSwipe && h.begin && h.begin(e.fingers))
                info.cancelled = true;
        }));
    l.push_back(swipe.update.listen(
        [h = handlers](IPointer::SSwipeUpdateEvent e, Event::SCallbackInfo &info) {
            if (!g_replayingSwipe && h.update && h.update(e.delta.x, e.delta.y))
                info.cancelled = true;
        }));
    l.push_back(
        swipe.end.listen([h = handlers](IPointer::SSwipeEndEvent e, Event::SCallbackInfo &info) {
            if (!g_replayingSwipe && h.end && h.end(e.cancelled))
                info.cancelled = true;
        }));
    return l;
}

void CHyprlandUtils::replaySwipe(unsigned fingers,
                                 const std::vector<std::pair<double, double>> &updates) const {
    if (!g_pInputManager)
        return;
    g_replayingSwipe = true;
    g_pInputManager->onSwipeBegin({.timeMs = 0, .fingers = fingers});
    for (const auto &[dx, dy] : updates)
        g_pInputManager->onSwipeUpdate({.timeMs = 0, .fingers = fingers, .delta = {dx, dy}});
    g_replayingSwipe = false;
}

void CHyprlandUtils::postSocket2(const std::string &event, const std::string &data) const {
    if (auto &sock = IPC::Socket2::sock(); sock)
        sock->postEvent({event, data});
}

CHyprlandUtils::TimerHandle CHyprlandUtils::makeTimer(std::function<void()> fn) const {
    if (!g_pEventLoopManager || !fn)
        return nullptr;
    auto timer = makeShared<CEventLoopTimer>(
        std::nullopt, [fn](SP<CEventLoopTimer>, void *) { fn(); }, nullptr);
    g_pEventLoopManager->addTimer(timer);
    // The handle holds the only strong reference besides the event loop's list.
    auto *holder = new SP<CEventLoopTimer>(timer);
    return {holder, [](void *p) {
                auto *t = static_cast<SP<CEventLoopTimer> *>(p);
                (*t)->cancel();
                if (g_pEventLoopManager)
                    g_pEventLoopManager->removeTimer(*t);
                delete t;
            }};
}

void CHyprlandUtils::armTimer(const TimerHandle &timer, int ms) const {
    if (timer)
        (*static_cast<SP<CEventLoopTimer> *>(timer.get()))
            ->updateTimeout(std::chrono::milliseconds(ms));
}

std::string CHyprlandUtils::instanceSignature() const {
    return g_pCompositor ? g_pCompositor->m_instanceSignature : std::string();
}

bool CHyprlandUtils::isTimerArmed(const TimerHandle &timer) const {
    return timer && (*static_cast<SP<CEventLoopTimer> *>(timer.get()))->armed();
}

bool CHyprlandUtils::addLuaEvent(const std::string &name, std::vector<bool> stringArgs) const {
    std::vector<eLuaArg> args;
    for (const bool isString : stringArgs)
        args.push_back(isString ? eLuaArg::String : eLuaArg::Int);
    return addLuaEvent(name, args);
}

bool CHyprlandUtils::addLuaEvent(const std::string &name, const std::vector<eLuaArg> &args) const {
    if (!m_hHandle)
        return false;
    std::vector<Event::CEventBus::CCustomEvent::eType> types;
    for (const auto arg : args)
        types.push_back(arg == eLuaArg::String ? Event::CEventBus::CCustomEvent::TYPE_STRING
                        : arg == eLuaArg::Int  ? Event::CEventBus::CCustomEvent::TYPE_INT
                                               : Event::CEventBus::CCustomEvent::TYPE_BOOL);
    auto event = makeShared<Event::CEventBus::CCustomEvent>(name, types);
    if (!HyprlandAPI::addEvent(m_hHandle, event))
        return false;
    g_luaEvents[name] = event;
    return true;
}

void CHyprlandUtils::emitLuaEvent(const std::string &name,
                                  const std::vector<LuaEventArg> &args) const {
    const auto it = g_luaEvents.find(name);
    if (it == g_luaEvents.end() || !it->second)
        return;
    std::vector<Event::CEventBus::CCustomEvent::ValidVariant> values;
    for (const auto &arg : args)
        std::visit([&](const auto &v) { values.emplace_back(v); }, arg);
    (void)it->second->emit(values);
}

void CHyprlandUtils::refreshLuaEvents() const {
    if (!m_hHandle)
        return;
    for (const auto &[name, event] : g_luaEvents) {
        HyprlandAPI::removeEvent(m_hHandle, name);
        (void)HyprlandAPI::addEvent(m_hHandle, event);
    }
}

void CHyprlandUtils::removeLuaEvents() const {
    for (const auto &[name, event] : g_luaEvents)
        if (m_hHandle)
            HyprlandAPI::removeEvent(m_hHandle, name);
    g_luaEvents.clear();
}

uint64_t CHyprlandUtils::doLater(std::function<void()> fn) const {
    if (!g_pEventLoopManager || !fn)
        return 0;
    return g_pEventLoopManager->doLater(fn);
}

void CHyprlandUtils::cancelDoLater(uint64_t id) const {
    if (g_pEventLoopManager && id != 0)
        g_pEventLoopManager->removeDoLater(id);
}

std::vector<CHyprlandUtils::WorkspaceInfo> CHyprlandUtils::getAllWorkspaces() const {
    std::vector<WorkspaceInfo> workspaces;

    auto *state = workspaceState();
    if (!state)
        return workspaces;

    for (const auto &workspace : state->workspaces())
        workspaces.push_back(makeWorkspaceInfo(workspace.lock()));

    return workspaces;
}

std::optional<CHyprlandUtils::WorkspaceInfo>
CHyprlandUtils::getWorkspaceInfo(WorkspaceId id) const {
    auto workspace = findWorkspace(id);
    if (!workspace)
        return std::nullopt;
    return makeWorkspaceInfo(workspace);
}

CHyprlandUtils::WorkspaceId CHyprlandUtils::getActiveWorkspaceID() const {
    const auto monitor = focusedMonitor();
    if (!monitor || !monitor->m_activeWorkspace)
        return -1;
    return toPluginID(monitor->m_activeWorkspace);
}

std::vector<CHyprlandUtils::WorkspaceId>
CHyprlandUtils::getWorkspacesOnMonitor(std::string_view monitorSelector) const {
    const auto monitor = getMonitorBySelector(monitorSelector);
    if (!monitor)
        return {};
    return makeMonitorInfo(monitor).workspaces;
}

std::vector<CHyprlandUtils::MonitorInfo> CHyprlandUtils::getAllMonitors() const {
    std::vector<MonitorInfo> monitors;

    auto *state = monitorState();
    if (!state)
        return monitors;

    for (const auto &monitor : state->monitors()) {
        // Hyprland can keep placeholder/invalid monitors around (e.g. fallback/unset).
        // Filter them out for a cleaner and more stable external API.
        if (isUsableMonitor(monitor))
            monitors.push_back(makeMonitorInfo(monitor));
    }

    return monitors;
}

std::optional<CHyprlandUtils::MonitorInfo>
CHyprlandUtils::getMonitorInfo(std::string_view monitorSelector) const {
    const auto monitor = getMonitorBySelector(monitorSelector);
    if (!monitor)
        return std::nullopt;
    return makeMonitorInfo(monitor);
}

std::optional<CHyprlandUtils::MonitorId> CHyprlandUtils::getActiveMonitorID() const {
    if (const auto monitor = focusedMonitor(); monitor)
        return monitor->m_id;
    return std::nullopt;
}

std::optional<std::string> CHyprlandUtils::getFocusedMonitorName() const {
    if (const auto monitor = focusedMonitor(); monitor)
        return monitor->m_name;
    return std::nullopt;
}

size_t CHyprlandUtils::getMonitorCount() const {
    auto *state = monitorState();
    if (!state)
        return 0;
    return static_cast<size_t>(std::ranges::count_if(state->monitors(), isUsableMonitor));
}

std::string CHyprlandUtils::getCurrentLayout() const {
    // NOTE: Hyprland 0.54+ redesigned CLayoutManager into a window-operation manager;
    // per-monitor layout selection is no longer queryable via a global. Return unknown
    // until a replacement API is identified.
    return "unknown";
}

std::vector<std::string> CHyprlandUtils::getAvailableLayouts() const {
    // NOTE: Hyprland 0.54+ does not expose a runtime list of available layouts.
    // Return the known built-in set; update when a query API becomes available.
    return {"dwindle", "master"};
}

CHyprlandUtils::LayoutInfo CHyprlandUtils::getLayoutInfo() const {
    return {.name = "unknown",
            .description = "Layout query not supported in this Hyprland version"};
}

bool CHyprlandUtils::workspaceExists(WorkspaceId id) const {
    return findWorkspace(id) != nullptr;
}

CHyprlandUtils::WorkspaceId CHyprlandUtils::getNextAvailableWorkspaceID() const {
    WorkspaceId maxID = 0;
    if (auto *state = workspaceState()) {
        for (const auto &workspace : state->workspaces())
            maxID = std::max(maxID, toPluginID(workspace.lock()));
    }
    return maxID + 1;
}

size_t CHyprlandUtils::getTotalWindowCount() const {
    size_t count = 0;
    if (auto *state = workspaceState()) {
        for (const auto &workspace : state->workspaces())
            count += static_cast<size_t>(workspace->getWindowCount());
    }
    return count;
}

// ── window rules ────────────────────────────────────────────────────────────

namespace {

using WindowRuleSP = SP<Desktop::Rule::CWindowRule>;

/** @brief The Hyprland rule behind a handle. */
WindowRuleSP ruleOf(const CHyprlandUtils::WindowRuleHandle &handle) {
    return handle ? *static_cast<WindowRuleSP *>(handle.get()) : WindowRuleSP{};
}

/** @brief A rule with one effect ("workspace 3 silent"), allocated by Hyprland (see
 *         addWindowRule). */
std::expected<WindowRuleSP, std::string> buildRule(const std::string &effect) {
    auto rule = Desktop::Rule::CWindowRule::buildFromExecString(std::string(effect));
    if (!rule)
        return std::unexpected(rule.error());
    if (!*rule || (*rule)->effects().empty())
        return std::unexpected(std::format("Hyprland refused '{}'", effect));
    return *rule;
}

/** @brief A rule with `workspace <workspace>`, allocated by Hyprland (see addWindowRule). */
std::expected<WindowRuleSP, std::string> buildWorkspaceRule(const std::string &workspace) {
    return buildRule("workspace " + workspace);
}

CHyprlandUtils::WindowRuleHandle handleOf(WindowRuleSP rule) {
    return CHyprlandUtils::WindowRuleHandle(new WindowRuleSP(std::move(rule)),
                                            [](void *p) { delete static_cast<WindowRuleSP *>(p); });
}

} // namespace

bool CHyprlandUtils::isWindowMatchProperty(std::string_view key) const {
    const auto prop = Desktop::Rule::matchPropFromString(key);
    return prop && *prop != Desktop::Rule::RULE_PROP_EXEC_TOKEN &&
           *prop != Desktop::Rule::RULE_PROP_EXEC_PID;
}

namespace {

/** @brief Adds @p match to @p rule and registers it with Hyprland's rule engine. */
std::expected<CHyprlandUtils::WindowRuleHandle, std::string>
registerWithMatch(WindowRuleSP rule,
                  const std::vector<std::pair<std::string, std::string>> &match) {
    for (const auto &[key, value] : match) {
        const auto prop = Desktop::Rule::matchPropFromString(key);
        if (!prop)
            return std::unexpected(std::format("unknown match property '{}'", key));
        rule->registerMatch(*prop, value);
    }
    Desktop::Rule::ruleEngine()->registerRule(SP<Desktop::Rule::IRule>(rule));
    return handleOf(rule);
}

} // namespace

std::expected<CHyprlandUtils::WindowRuleHandle, std::string>
CHyprlandUtils::addWindowRule(const std::vector<std::pair<std::string, std::string>> &match,
                              const std::string &workspace) const {
    auto rule = buildWorkspaceRule(workspace);
    if (!rule)
        return std::unexpected(rule.error());
    return registerWithMatch(*rule, match);
}

std::expected<CHyprlandUtils::WindowRuleHandle, std::string>
CHyprlandUtils::addTagRule(const std::vector<std::pair<std::string, std::string>> &match,
                           const std::string &tag) const {
    auto rule = buildRule("tag +" + tag);
    if (!rule)
        return std::unexpected(rule.error());
    return registerWithMatch(*rule, match);
}

void CHyprlandUtils::removeWindowRule(const WindowRuleHandle &handle) const {
    if (const auto rule = ruleOf(handle))
        Desktop::Rule::ruleEngine()->unregisterRule(SP<Desktop::Rule::IRule>(rule));
}

bool CHyprlandUtils::windowMatchesRule(const WindowRuleHandle &handle,
                                       std::string_view address) const {
    const auto rule = ruleOf(handle);
    const auto window = findWindow(address);
    return rule && window && rule->matches(window, false);
}

std::vector<std::string> CHyprlandUtils::getMappedWindows() const {
    std::vector<std::string> out;
    auto &views = Desktop::viewState();
    if (!views)
        return out;
    for (const auto &window : views->windows())
        if (window && window->mapped())
            out.push_back(windowAddress(window));
    return out;
}

std::optional<std::pair<int64_t, CHyprlandUtils::WindowRuleHandle>>
CHyprlandUtils::spawnPlaced(const std::string &command, const std::string &workspace) const {
    auto rule = buildWorkspaceRule(workspace);
    if (!rule || !g_pCompositor)
        return std::nullopt;
    static std::mt19937_64 random{std::random_device{}()};
    const auto token = std::format("vdm-{:016x}", random());
    const std::string socket = g_pCompositor->m_wlDisplaySocket;

    const pid_t child = fork();
    if (child < 0)
        return std::nullopt;
    if (child == 0) {
        // As Hyprland's own exec: default limits and signal mask, no output.
        g_pCompositor->restoreNofile();
        sigset_t set;
        sigemptyset(&set);
        sigprocmask(SIG_SETMASK, &set, nullptr);
        setenv("WAYLAND_DISPLAY", socket.c_str(), 1);
        setenv(Desktop::Rule::EXEC_RULE_ENV_NAME, token.c_str(), 1);
        if (const int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC); devnull != -1) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
        }
        execl("/bin/sh", "/bin/sh", "-c", command.c_str(), nullptr);
        _exit(127);
    }
    // Hyprland reaps its children (SA_NOCLDWAIT).
    (*rule)->markAsExecRule(token, static_cast<uint64_t>(child), false);
    (*rule)->registerMatch(Desktop::Rule::RULE_PROP_EXEC_TOKEN, token);
    (*rule)->registerMatch(Desktop::Rule::RULE_PROP_EXEC_PID, std::to_string(child));
    Desktop::Rule::ruleEngine()->registerRule(SP<Desktop::Rule::IRule>(*rule));
    return std::pair{static_cast<int64_t>(child), handleOf(*rule)};
}

namespace {

/** @brief The special workspace Hyprland addresses as @p name, created on @p monitor if missing. */
PHLWORKSPACE specialWorkspace(const std::string &name, const PHLMONITOR &monitor) {
    auto *state = workspaceState();
    auto &resolver = State::Workspace::resolver();
    if (!state || !resolver)
        return nullptr;
    const auto target = resolver->getWorkspaceTargetFromString(name);
    if (!target.valid() || target.type != Workspace::eWorkspaceType::SPECIAL)
        return nullptr;
    auto workspace = state->find(target);
    if (!workspace && monitor) {
        workspace = state->create(target, monitor);
        if (workspace)
            workspace->ready();
    }
    return workspace;
}

} // namespace

std::map<std::string, std::string> CHyprlandUtils::getOpenSpecialWorkspaces() const {
    std::map<std::string, std::string> open;
    if (auto *state = monitorState()) {
        for (const auto &monitor : state->monitors()) {
            if (isUsableMonitor(monitor) && monitor->m_activeSpecialWorkspace)
                open[monitor->m_name] = monitor->m_activeSpecialWorkspace->addressableName();
        }
    }
    return open;
}

bool CHyprlandUtils::toggleSpecialWorkspace(const std::string &name) const {
    const auto workspace = specialWorkspace(name, focusedMonitor());
    return workspace && Config::Actions::toggleSpecial(workspace).has_value();
}

bool CHyprlandUtils::showSpecialWorkspace(const std::string &name,
                                          std::string_view connector) const {
    const auto monitor = getMonitorBySelector(connector);
    const auto workspace = monitor ? specialWorkspace(name, monitor) : nullptr;
    if (!workspace)
        return false;
    if (monitor->m_activeSpecialWorkspace != workspace)
        monitor->setSpecialWorkspace(workspace);
    return true;
}

bool CHyprlandUtils::hideSpecialWorkspace(std::string_view connector) const {
    const auto monitor = getMonitorBySelector(connector);
    if (!monitor)
        return false;
    if (monitor->m_activeSpecialWorkspace)
        monitor->setSpecialWorkspace(nullptr);
    return true;
}

bool CHyprlandUtils::moveWindowToNamedWorkspace(std::string_view address,
                                                const std::string &name) const {
    const auto window = findWindow(address);
    if (!window)
        return false;
    if (name.starts_with("special:")) {
        const auto monitor = window->m_monitor.lock();
        const auto target = specialWorkspace(name, monitor ? monitor : focusedMonitor());
        return target && Config::Actions::moveToWorkspace(target, /*silent=*/true, window).has_value();
    }
    return Config::Actions::moveToWorkspace(name, /*silent=*/true, window).has_value();
}

CHyprSignalListener
CHyprlandUtils::onSpecialWorkspaceChanged(std::function<void(const std::string &)> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.workspace.specialActive.listen([callback](PHLWORKSPACE, PHLMONITOR m) {
        if (m)
            callback(m->m_name);
    });
}

CHyprSignalListener
CHyprlandUtils::onFocusedOutputChanged(std::function<void(const std::string &)> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.monitor.focused.listen([callback](PHLMONITOR m) {
        if (m)
            callback(m->m_name);
    });
}

CHyprSignalListener
CHyprlandUtils::onWindowOpened(std::function<void(const std::string &)> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.window.open.listen([callback](PHLWINDOW w) {
        if (w)
            callback(windowAddress(w));
    });
}

namespace {

/** @brief Listeners of every lid switch device, present and future. */
struct SLidWatcher {
    std::function<void(bool)> callback;
    std::vector<CHyprSignalListener> listeners;

    void watch(const Hyprutils::Memory::CSharedPointer<Aquamarine::ISwitch> &device) {
        if (!device)
            return;
        listeners.push_back(device->events.fire.listen(
            [cb = callback](Aquamarine::ISwitch::SFireEvent event) {
                if (event.type == Aquamarine::ISwitch::AQ_SWITCH_TYPE_LID)
                    cb(event.enable);
            }));
    }
};

} // namespace

std::shared_ptr<void> CHyprlandUtils::onLidSwitch(std::function<void(bool closed)> callback) const {
    if (!callback || !g_pInputManager || !g_pCompositor || !g_pCompositor->m_aqBackend)
        return nullptr;
    auto watcher = std::make_shared<SLidWatcher>();
    watcher->callback = std::move(callback);
    for (const auto &sw : g_pInputManager->m_switches)
        watcher->watch(sw.pDevice.lock());
    // Devices added later: Hyprland follows them too, next to this listener.
    std::weak_ptr<SLidWatcher> weak = watcher;
    watcher->listeners.push_back(g_pCompositor->m_aqBackend->events.newSwitch.listen(
        [weak](Hyprutils::Memory::CSharedPointer<Aquamarine::ISwitch> device) {
            if (const auto w = weak.lock())
                w->watch(device);
        }));
    return watcher;
}

std::optional<bool> CHyprlandUtils::readLidState() {
    // Only a Hyprland that drives the hardware (DRM, with a session) has this machine's lid:
    // a nested instance does not, and must not follow it.
    if (!g_pCompositor || !g_pCompositor->m_aqBackend || !g_pCompositor->m_aqBackend->hasSession())
        return std::nullopt;
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/acpi/button/lid", ec)) {
        std::ifstream file(entry.path() / "state");
        std::string line;
        if (file && std::getline(file, line)) {
            if (line.find("closed") != std::string::npos)
                return true;
            if (line.find("open") != std::string::npos)
                return false;
        }
    }
    return std::nullopt;
}

CHyprSignalListener CHyprlandUtils::onWindowMoved(
    std::function<void(const std::string &, std::optional<WorkspaceId>)> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.window.moveToWorkspace.listen([callback](PHLWINDOW w, PHLWORKSPACE to) {
        if (!w)
            return;
        std::optional<WorkspaceId> id;
        if (to && to->type() != Workspace::eWorkspaceType::SPECIAL && to->numberedID())
            id = toPluginID(to);
        callback(windowAddress(w), id);
    });
}

CHyprSignalListener
CHyprlandUtils::onWindowClosed(std::function<void(const std::string &)> callback) const {
    auto &bus = Event::bus();
    if (!bus || !callback)
        return nullptr;
    return bus->m_events.window.close.listen([callback](PHLWINDOW w) {
        if (w)
            callback(windowAddress(w));
    });
}

} // namespace VDM
