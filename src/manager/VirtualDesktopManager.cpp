#include "manager/VirtualDesktopManager.hpp"

#include "config/LuaApi.hpp"
#include "core/WorkspaceScheme.hpp"
#include "log/LoggerFacade.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace VDM {

namespace {

/** @brief Marks the plugin as changing workspaces itself for the guard's lifetime. */
class CApplyingGuard {
public:
    explicit CApplyingGuard(bool &flag)
        : m_flag(flag),
          m_previous(flag) {
        m_flag = true;
    }
    ~CApplyingGuard() { m_flag = m_previous; }
    CApplyingGuard(const CApplyingGuard &) = delete;
    CApplyingGuard &operator=(const CApplyingGuard &) = delete;

private:
    bool &m_flag;
    bool m_previous;
};

} // namespace

CVirtualDesktopManager &CVirtualDesktopManager::getInstance() {
    static CVirtualDesktopManager s_instance;
    return s_instance;
}

void CVirtualDesktopManager::initialize() {
    m_hypr = &CHyprlandUtils::get();
    m_initialized = m_hypr->isInitialized();

    // Hyprland clears every workspace rule on reload: declarations and rules are rebuilt
    // from the new parse.
    m_configPreReloadListener = m_hypr->onConfigPreReload([this] {
        Lua::resetDeclarations();
        m_reportedRuleConflicts.clear();
    });
    m_configReloadListener = m_hypr->onConfigReloaded([this] { applyConfig(); });
    m_monitorListeners = m_hypr->onMonitorsChanged([this] { scheduleSync(); });
    m_workspaceActiveListener =
        m_hypr->onWorkspaceActivated([this](Scheme::WorkspaceId id, const std::string &monitor) {
            onWorkspaceActivated(id, monitor);
        });

    // Hyprland reloads the configuration after loading any plugin (and right away when the
    // plugin comes from hl.plugin.load): the workspaces are set up on that reload.
    AppLog::logInfo("initialize: waiting for the configuration reload");
}

void CVirtualDesktopManager::applyConfig() {
    const auto &declarations = Lua::declarations();

    if (declarations.hasErrors && m_configApplied) {
        AppLog::logWarn("configuration has errors: keeping the previous desktop settings");
    } else {
        const auto next = declarations.desktops.value_or(SDesktopsConfig{});
        if (!m_configApplied || next != m_model.config()) {
            AppLog::logInfo(std::format("desktops: count {}, stride {}, max_slots {}", next.count,
                                        next.stride, next.maxSlots));
            if (m_configApplied && next.count < m_model.count() &&
                next.stride == m_model.config().stride)
                releaseRemovedDesktops(next.count);
            std::map<std::string, int> before;
            for (const auto &group : m_model.groups())
                before[group] = m_model.activeDesktop(group);
            m_model.configure(next);
            // A group on a desktop that no longer exists moved to the last one: show it.
            for (const auto &[group, desktop] : before)
                if (m_model.activeDesktop(group) != desktop)
                    m_groupsToShow.push_back(group);
        }
        m_configApplied = true;
    }

    syncFromHyprland();
    for (const auto &group : std::exchange(m_groupsToShow, {}))
        (void)switchDesktop(SDesktopTarget::desktop(m_model.activeDesktop(group)), group,
                            std::nullopt);
}

void CVirtualDesktopManager::releaseRemovedDesktops(int newCount) {
    std::vector<Scheme::WorkspaceId> released;
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->isStatic)
            continue;
        for (int desktop = newCount + 1; desktop <= m_model.count(); ++desktop) {
            const auto id = m_model.workspaceId(desktop, *slot);
            m_hypr->releaseManagedWorkspaceRule(id);
            released.push_back(id);
        }
    }
    if (released.empty())
        return;
    std::string list;
    for (const auto id : released)
        list += (list.empty() ? "" : ", ") + std::to_string(id);
    const auto message =
        std::format("Desktops {}-{} removed: workspaces {} are no longer kept; their windows "
                    "stay where they are",
                    newCount + 1, m_model.count(), list);
    AppLog::logWarn(message);
    m_hypr->notify(CHyprlandUtils::NotificationLevel::Warn, message, 5000);
}

void CVirtualDesktopManager::scheduleSync() {
    if (m_pendingSync != 0 || !m_hypr || !m_configApplied)
        return;
    m_pendingSync = m_hypr->doLater([this] {
        m_pendingSync = 0;
        AppLog::logInfo("outputs changed: re-applying VDM workspaces");
        syncFromHyprland();
    });
}

void CVirtualDesktopManager::shutdown() {
    m_configReloadListener.reset();
    m_configPreReloadListener.reset();
    m_monitorListeners.clear();
    m_workspaceActiveListener.reset();
    if (m_hypr) {
        m_hypr->cancelDoLater(m_pendingSync);
        m_hypr->cancelDoLater(m_pendingFollow);
    }
    m_pendingSync = 0;
    m_pendingFollow = 0;
    m_configApplied = false;
    if (m_hypr)
        m_hypr->releaseManagedWorkspaceRules();

    m_initialized = false;
    m_model = {};
    m_layout.setVirtualDesktopCount(0);
    m_hypr = nullptr;
}

void CVirtualDesktopManager::ensureWorkspace(Scheme::WorkspaceId id, const std::string &connector,
                                             const std::string &name) {
    // The rule is what keeps the workspace persistent and on its output across Hyprland's
    // reconciliation passes (configuration reloads, output changes).
    if (!m_hypr->setManagedWorkspaceRule(id, connector, name))
        AppLog::logWarn(std::format("sync: failed to install the rule of workspace {}", id));

    if (!m_hypr->workspaceExists(id)) {
        // Created directly on its output and already persistent: Hyprland only keeps weak
        // references, so a hidden non-persistent workspace would be destroyed at once.
        if (m_hypr->createWorkspace(id, name, /*silent=*/true, connector, /*persistent=*/true) ==
            -1)
            AppLog::logWarn(
                std::format("sync: failed to create workspace {} on {}", id, connector));
        return;
    }

    // Existing workspace: adopt it, name it and place it where it belongs.
    (void)m_hypr->setWorkspacePersistent(id, true);
    if (const auto info = m_hypr->getWorkspaceInfo(id); info && info->name != name)
        (void)m_hypr->renameWorkspace(id, name);
    if (!m_hypr->moveWorkspaceToMonitor(id, connector, /*silent=*/true))
        AppLog::logWarn(std::format("sync: failed to place workspace {} on {}", id, connector));
}

void CVirtualDesktopManager::retireLane(const SSlot &gone) {
    const SSlot *target = nullptr;
    if (!gone.group.empty()) {
        const auto inGroup = m_model.slotsOfGroup(gone.group);
        if (!inGroup.empty())
            target = inGroup.front();
    }
    if (!target && !m_model.managedSlots().empty())
        target = m_model.managedSlots().front();

    const int last = gone.isStatic ? 1 : m_model.count();
    for (int desktop = 1; desktop <= last; ++desktop) {
        const auto from = m_model.workspaceId(desktop, gone);
        if (target) {
            const int into = gone.isStatic ? 1 : desktop;
            const auto to = m_model.workspaceId(into, *target);
            for (const auto &window : m_hypr->getWindowsOnWorkspace(from)) {
                if (!m_hypr->moveWindowToWorkspace(window, to))
                    AppLog::logWarn(
                        std::format("lane {} gone: cannot move {} to {}", gone.lane, window, to));
            }
        }
        m_hypr->releaseManagedWorkspaceRule(from);
    }
    AppLog::logInfo(std::format("lane {} ({}) gone: windows merged into {}", gone.lane,
                                gone.connector, target ? target->connector : "nothing"));
}

void CVirtualDesktopManager::rebuildLayout(
    const std::vector<CHyprlandUtils::MonitorInfo> &monitors) {
    m_layout.setVirtualDesktopCount(m_model.count());
    for (const auto *slot : m_model.managedSlots()) {
        const auto monitor =
            std::ranges::find(monitors, slot->connector, &CHyprlandUtils::MonitorInfo::name);
        if (monitor == monitors.end())
            continue;
        for (auto &vd : m_layout.getVirtualDesktops())
            vd.bindWorkspace(monitor->id, m_model.workspaceId(vd.getID(), *slot));
    }
    m_layout.setActiveVirtualDesktop(m_model.activeDesktop(MAIN_GROUP));
}

void CVirtualDesktopManager::reportRuleConflicts() {
    for (const auto &rule : m_hypr->getUserWorkspaceRules()) {
        const auto id = Scheme::singleWorkspaceId(rule.workspace);
        if (!id || !m_model.locate(*id) || !m_reportedRuleConflicts.insert(rule.workspace).second)
            continue;
        const auto message = std::format(
            "Workspace rule '{}' targets a workspace managed by the plugin: the plugin's rule "
            "takes precedence",
            rule.workspace);
        AppLog::logWarn(message);
        m_hypr->notify(CHyprlandUtils::NotificationLevel::Warn, message, 5000);
    }
}

void CVirtualDesktopManager::adoptActiveDesktops() {
    for (const auto &group : m_model.groups()) {
        const auto slots = m_model.slotsOfGroup(group);
        int desktop = 1;
        if (const auto info = m_hypr->getMonitorInfo(slots.front()->connector)) {
            const auto location = m_model.locate(info->activeWorkspaceID);
            if (location && location->lane == slots.front()->lane)
                desktop = location->desktop;
        }
        m_model.setActiveDesktop(group, desktop);
        AppLog::logInfo(std::format("adopt: group {} starts on desktop {}", group, desktop));
    }
}

bool CVirtualDesktopManager::syncFromHyprland() {
    if (!m_hypr)
        return false;

    const auto monitors = m_hypr->getAllMonitors();
    if (monitors.empty()) {
        AppLog::logInfo("sync: no output yet, skipping");
        return false;
    }

    CApplyingGuard applying(m_applying);
    const auto previous = m_model.slots();
    std::vector<std::string> connectors;
    for (const auto &monitor : monitors)
        connectors.push_back(monitor.name);
    m_model.setOutputs(std::move(connectors));

    AppLog::logInfo(
        std::format("sync: {} output(s), {} desktop(s)", monitors.size(), m_model.count()));

    for (const auto &slot : m_model.slots()) {
        if (!slot.managed) {
            AppLog::logWarn(std::format("sync: {} is beyond max_slots ({}), left unmanaged",
                                        slot.connector, m_model.config().maxSlots));
            continue;
        }
        const int last = slot.isStatic ? 1 : m_model.count();
        for (int desktop = 1; desktop <= last; ++desktop)
            ensureWorkspace(m_model.workspaceId(desktop, slot), slot.connector,
                            m_model.workspaceName(desktop, slot));
    }

    // Lanes whose slot is gone: merge their windows, release their workspaces.
    for (const auto &gone : previous)
        if (gone.managed && !m_model.slotForLane(gone.lane))
            retireLane(gone);

    // A new slot, or a slot now on another output, shows its group's desktop. Not on the
    // first sync: what the outputs show at load is adopted as it is.
    if (!previous.empty()) {
        for (const auto *slot : m_model.managedSlots()) {
            const auto before = std::ranges::find_if(
                previous, [&](const SSlot &old) { return old.managed && old.lane == slot->lane; });
            if (before != previous.end() && before->connector == slot->connector)
                continue;
            const int desktop = slot->isStatic ? 1 : m_model.activeDesktop(slot->group);
            (void)m_hypr->switchToWorkspaceOnMonitor(m_model.workspaceId(desktop, *slot),
                                                     slot->connector);
        }
    }

    reportRuleConflicts();
    if (previous.empty())
        adoptActiveDesktops();
    rebuildLayout(monitors);
    return true;
}

Result<bool> CVirtualDesktopManager::switchDesktop(const SDesktopTarget &target,
                                                   const std::optional<std::string> &group,
                                                   const std::optional<std::string> &output) {
    if (!m_hypr || !m_configApplied || m_model.slots().empty())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");

    const auto targetGroup = m_model.targetGroup(group, output, m_hypr->getFocusedMonitorName());
    if (!targetGroup)
        return std::unexpected(targetGroup.error());
    const auto desktop = m_model.targetDesktop(*targetGroup, target);
    if (!desktop)
        return std::unexpected(desktop.error());

    // A native change may have left a slot elsewhere: only a group already showing the
    // desktop everywhere is a no-op.
    if (*desktop == m_model.activeDesktop(*targetGroup) && groupShows(*targetGroup, *desktop))
        return false;

    {
        CApplyingGuard applying(m_applying);
        for (const auto *slot : m_model.slotsOfGroup(*targetGroup)) {
            const auto id = m_model.workspaceId(*desktop, *slot);
            ensureWorkspace(id, slot->connector, m_model.workspaceName(*desktop, *slot));
            // Focus stays on the focused output, the cursor does not move.
            if (!m_hypr->switchToWorkspaceOnMonitor(id, slot->connector))
                AppLog::logError(
                    std::format("switch: cannot show workspace {} on {}", id, slot->connector));
        }
    }

    AppLog::logInfo(std::format("switch: group {} from desktop {} to {}", *targetGroup,
                                m_model.activeDesktop(*targetGroup), *desktop));
    m_model.setActiveDesktop(*targetGroup, *desktop);
    if (*targetGroup == MAIN_GROUP)
        m_layout.setActiveVirtualDesktop(*desktop);
    return true;
}

bool CVirtualDesktopManager::groupShows(std::string_view group, int desktop) const {
    for (const auto *slot : m_model.slotsOfGroup(group)) {
        const auto info = m_hypr->getMonitorInfo(slot->connector);
        if (!info || info->activeWorkspaceID != m_model.workspaceId(desktop, *slot))
            return false;
    }
    return true;
}

void CVirtualDesktopManager::onWorkspaceActivated(Scheme::WorkspaceId workspace,
                                                  const std::string &monitor) {
    if (m_applying || !m_configApplied || !m_model.config().syncExternal)
        return;
    const auto location = m_model.locate(workspace);
    const auto *slot = m_model.slotForConnector(monitor);
    // Only a managed workspace shown on its own slot counts; static slots never switch.
    if (!location || !slot || !slot->managed || slot->group.empty() || slot->lane != location->lane)
        return;
    if (location->desktop == m_model.activeDesktop(slot->group))
        return;

    // Inside Hyprland's handler: follow on the next iteration, the latest change wins.
    m_followGroup = slot->group;
    m_followDesktop = location->desktop;
    if (m_pendingFollow != 0)
        return;
    m_pendingFollow = m_hypr->doLater([this] {
        m_pendingFollow = 0;
        AppLog::logInfo(std::format("native change: group {} follows desktop {}", m_followGroup,
                                    m_followDesktop));
        if (auto result = switchDesktop(SDesktopTarget::desktop(m_followDesktop), m_followGroup,
                                        std::nullopt);
            !result)
            AppLog::logWarn(std::format("native change: {}", result.error().message));
    });
}

Result<CHyprlandUtils::WindowInfo>
CVirtualDesktopManager::resolveWindow(const std::optional<std::string> &address) const {
    if (!address) {
        if (auto focused = m_hypr->getFocusedWindow())
            return *focused;
        return fail(eErrorCode::NotFound, "no window has focus");
    }
    const auto canonical = normalizeAddress(*address);
    if (!canonical)
        return fail(eErrorCode::BadArgument, std::format("'{}' is not a window address", *address));
    if (auto window = m_hypr->getWindow(*canonical))
        return *window;
    return fail(eErrorCode::NotFound, std::format("no window {}", *canonical));
}

std::optional<SRect> CVirtualDesktopManager::outputRect(const std::string &connector) const {
    const auto info = m_hypr->getMonitorInfo(connector);
    if (!info)
        return std::nullopt;
    return SRect{static_cast<double>(info->x), static_cast<double>(info->y),
                 static_cast<double>(info->width), static_cast<double>(info->height)};
}

Result<void> CVirtualDesktopManager::moveWindow(const SMoveRequest &request) {
    if (!m_hypr || !m_configApplied || m_model.slots().empty())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    if (request.desktop < 1 || request.desktop > m_model.count())
        return fail(eErrorCode::NotFound,
                    std::format("no desktop {} (there are {})", request.desktop, m_model.count()));

    const auto window = resolveWindow(request.window);
    if (!window)
        return std::unexpected(window.error());

    // Destination slot: the given one, else the window's own, else the focused output's.
    const SSlot *destination = nullptr;
    if (request.slot) {
        if (*request.slot < 0 || static_cast<size_t>(*request.slot) >= m_model.slots().size())
            return fail(eErrorCode::NotFound, std::format("no slot {}", *request.slot));
        destination = &m_model.slots()[static_cast<size_t>(*request.slot)];
    } else if (request.output) {
        destination = m_model.slotForConnector(*request.output);
        if (!destination)
            return fail(eErrorCode::NotFound, std::format("no output named '{}'", *request.output));
    } else {
        if (const auto location = m_model.locate(window->workspace); location && !window->special)
            destination = m_model.slotForLane(location->lane);
        if (!destination)
            if (const auto focused = m_hypr->getFocusedMonitorName())
                destination = m_model.slotForConnector(*focused);
        if (!destination)
            destination = &m_model.slots().front();
    }
    if (!destination->managed)
        return fail(eErrorCode::NotApplicable,
                    std::format("output '{}' is not managed", destination->connector));

    const auto id = m_model.workspaceId(request.desktop, *destination);
    ensureWorkspace(id, destination->connector,
                    m_model.workspaceName(request.desktop, *destination));
    if (window->workspace != id && !m_hypr->moveWindowToWorkspace(window->address, id))
        return fail(eErrorCode::Internal,
                    std::format("cannot move {} to workspace {}", window->address, id));

    if (window->floating) {
        const SRect rect{window->x, window->y, window->w, window->h};
        const auto to = outputRect(destination->connector);
        const auto from = outputRect(window->monitor);
        std::optional<SRect> placed;
        if (to && request.x && request.y)
            placed = placeOnOutput(rect, *to, *request.x, *request.y);
        else if (to && from && window->monitor != destination->connector)
            placed = carryToOutput(rect, *from, *to);
        if (placed &&
            !m_hypr->setWindowGeometry(window->address, placed->x, placed->y, placed->w, placed->h))
            AppLog::logWarn(std::format("move: cannot place floating window {}", window->address));
    }

    AppLog::logInfo(std::format("move: window {} to desktop {} on {}", window->address,
                                request.desktop, destination->connector));

    if (request.follow && !destination->group.empty()) {
        if (auto switched = switchDesktop(SDesktopTarget::desktop(request.desktop),
                                          destination->group, std::nullopt);
            !switched)
            return std::unexpected(switched.error());
    }
    return {};
}

Result<void> CVirtualDesktopManager::focusWindow(const std::string &address) {
    if (!m_hypr || !m_configApplied)
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    const auto window = resolveWindow(address);
    if (!window)
        return std::unexpected(window.error());

    // On a hidden desktop of a group: show the whole desktop first, then focus.
    if (const auto location = m_model.locate(window->workspace); location && !window->special) {
        const auto *slot = m_model.slotForLane(location->lane);
        if (slot && !slot->group.empty() &&
            location->desktop != m_model.activeDesktop(slot->group)) {
            if (auto switched = switchDesktop(SDesktopTarget::desktop(location->desktop),
                                              slot->group, std::nullopt);
                !switched)
                return std::unexpected(switched.error());
        }
    }

    if (!m_hypr->focusWindow(window->address))
        return fail(eErrorCode::Internal, std::format("cannot focus {}", window->address));
    return {};
}

Result<void> CVirtualDesktopManager::renameDesktop(int desktop, const std::string &name) {
    if (!m_hypr || !m_configApplied)
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    if (auto renamed = m_model.rename(desktop, name); !renamed)
        return renamed;
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->isStatic && desktop != 1)
            continue;
        ensureWorkspace(m_model.workspaceId(desktop, *slot), slot->connector,
                        m_model.workspaceName(desktop, *slot));
    }
    if (desktop >= 1 && desktop <= m_layout.getVirtualDesktopCount())
        m_layout.getVirtualDesktops()[static_cast<size_t>(desktop - 1)].setName(name);
    AppLog::logInfo(std::format("rename: desktop {} is now '{}'", desktop, name));
    return {};
}

Result<void> CVirtualDesktopManager::execute(const SVdctlCommand &command) {
    return std::visit(
        [this](const auto &c) -> Result<void> {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, SSwitchCommand>) {
                auto result = switchDesktop(c.target, c.group, c.output);
                if (!result)
                    return std::unexpected(result.error());
                return {};
            } else if constexpr (std::is_same_v<T, SMoveCommand>) {
                return moveWindow(c.request);
            } else if constexpr (std::is_same_v<T, SRenameCommand>) {
                return renameDesktop(c.desktop, c.name);
            } else if constexpr (std::is_same_v<T, SProfileCommand>) {
                return fail(eErrorCode::NotApplicable,
                            "monitor profiles are not available yet (planned for v0.2)");
            } else if constexpr (std::is_same_v<T, SFocusCommand>) {
                return focusWindow(c.window);
            } else {
                return fail(eErrorCode::NotApplicable,
                            "swapping windows is not available yet (planned for v0.3)");
            }
        },
        command);
}

std::string CVirtualDesktopManager::toString(bool detailed) const {
    return detailed ? m_layout.toStringDetailed(false) : m_layout.toString(false);
}

} // namespace VDM