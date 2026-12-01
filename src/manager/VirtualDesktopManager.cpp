#include "manager/VirtualDesktopManager.hpp"

#include "config/LuaApi.hpp"
#include "core/WorkspaceScheme.hpp"
#include "log/LoggerFacade.hpp"

#include <algorithm>
#include <format>

namespace VDM {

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
            m_model.configure(next);
        }
        m_configApplied = true;
    }

    syncFromHyprland();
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
    if (m_hypr) {
        m_hypr->cancelDoLater(m_pendingSync);
    }
    m_pendingSync = 0;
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

    // Existing workspace: adopt it and place it where it belongs.
    (void)m_hypr->setWorkspacePersistent(id, true);
    if (!m_hypr->moveWorkspaceToMonitor(id, connector, /*silent=*/true))
        AppLog::logWarn(std::format("sync: failed to place workspace {} on {}", id, connector));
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

void CVirtualDesktopManager::detectActiveDesktop() {
    const auto activeMonitor = m_hypr->getActiveMonitorID();
    const auto activeWorkspace = m_hypr->getActiveWorkspaceID();
    if (!activeMonitor || activeWorkspace < 0)
        return;
    const auto info = m_hypr->getMonitorInfo(std::to_string(*activeMonitor));
    if (!info)
        return;
    const auto *slot = m_model.slotForConnector(info->name);
    const auto location = m_model.locate(activeWorkspace);
    if (!slot || !slot->managed || slot->group.empty() || !location || location->lane != slot->lane)
        return;
    m_model.setActiveDesktop(slot->group, location->desktop);
    AppLog::logTrace(std::format("sync: group {} on desktop {}", slot->group, location->desktop));
}

bool CVirtualDesktopManager::syncFromHyprland() {
    if (!m_hypr)
        return false;

    const auto monitors = m_hypr->getAllMonitors();
    if (monitors.empty()) {
        AppLog::logInfo("sync: no output yet, skipping");
        return false;
    }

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

    reportRuleConflicts();
    detectActiveDesktop();
    rebuildLayout(monitors);
    return true;
}

bool CVirtualDesktopManager::activateVirtualDesktop(int desktopId) {
    if (!m_hypr || desktopId < 1 || desktopId > m_model.count())
        return false;

    bool ok = true;
    for (const auto *slot : m_model.managedSlots()) {
        if (slot->group != MAIN_GROUP)
            continue;
        const auto id = m_model.workspaceId(desktopId, *slot);
        ensureWorkspace(id, slot->connector, m_model.workspaceName(desktopId, *slot));
        // Shows it without stealing focus from the focused output.
        ok = m_hypr->switchToWorkspaceOnMonitor(id, slot->connector) && ok;
    }

    m_model.setActiveDesktop(MAIN_GROUP, desktopId);
    m_layout.setActiveVirtualDesktop(desktopId);
    return ok;
}

std::string CVirtualDesktopManager::toString(bool detailed) const {
    return detailed ? m_layout.toStringDetailed(false) : m_layout.toString(false);
}

} // namespace VDM