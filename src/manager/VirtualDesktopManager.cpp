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
    m_configPreReloadListener = m_hypr->onConfigPreReload([] { Lua::resetDeclarations(); });
    m_configReloadListener = m_hypr->onConfigReloaded([this] { applyConfig(); });
    m_monitorListeners = m_hypr->onMonitorsChanged([this] { scheduleSync(); });

    if (m_hypr->isParsingConfig()) {
        AppLog::logInfo("initialize: loaded from the configuration, waiting for its reload");
    } else {
        AppLog::logInfo("initialize: loaded by hand, reloading the configuration");
        m_pendingReload = m_hypr->requestConfigReload();
    }
}

void CVirtualDesktopManager::applyConfig() {
    m_pendingReload = 0;
    const auto &declarations = Lua::declarations();

    if (declarations.hasErrors && m_configApplied) {
        AppLog::logWarn("configuration has errors: keeping the previous desktop settings");
    } else {
        const auto next = declarations.desktops.value_or(SDesktopsConfig{});
        if (!m_configApplied || next != m_config) {
            AppLog::logInfo(std::format("desktops: count {}, stride {}, max_slots {}", next.count,
                                        next.stride, next.maxSlots));
            m_config = next;
            m_layout.setVirtualDesktopCount(m_config.count);
            m_workspaceStride = m_config.stride;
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
        m_hypr->cancelDoLater(m_pendingReload);
    }
    m_pendingSync = 0;
    m_pendingReload = 0;
    m_configApplied = false;
    if (m_hypr)
        m_hypr->releaseManagedWorkspaceRules();

    m_initialized = false;
    m_layout.setVirtualDesktopCount(0);
    m_hypr = nullptr;
}

std::vector<CHyprlandUtils::MonitorInfo> CVirtualDesktopManager::getSortedMonitors() const {
    if (!m_hypr)
        return {};

    auto monitors = m_hypr->getAllMonitors();
    Scheme::sortIntoSlots(monitors);
    return monitors;
}

CHyprlandUtils::WorkspaceId
CVirtualDesktopManager::computeWorkspaceIdFor(int desktopId, size_t monitorIndex) const {
    return Scheme::workspaceIdFor(desktopId, monitorIndex, m_workspaceStride);
}

bool CVirtualDesktopManager::syncFromHyprland() {
    if (!m_hypr)
        return false;

    const auto monitors = getSortedMonitors();
    if (monitors.empty()) {
        AppLog::logInfo("syncFromHyprland: no output yet, skipping");
        return false;
    }

    AppLog::logInfo(std::format("syncFromHyprland: {} monitor(s), {} virtual desktop(s)",
                                monitors.size(), m_layout.getVirtualDesktopCount()));

    // Populate bindings for all desktops based on our deterministic mapping.
    // Also ensure that the target workspaces exist in Hyprland and live on the
    // correct monitor. Notifications are suppressed to avoid startup spam.
    for (auto &vd : m_layout.getVirtualDesktops()) {
        for (size_t i = 0; i < monitors.size(); ++i) {
            const auto wsId = computeWorkspaceIdFor(vd.getID(), i);
            const auto wsName = std::format("vd{}:{}", vd.getID(), monitors[i].name);
            vd.bindWorkspace(monitors[i].id, wsId);

            // The rule is what keeps the workspace persistent and on its monitor across
            // Hyprland's reconciliation passes (config reloads, monitor changes).
            if (!m_hypr->setManagedWorkspaceRule(wsId, monitors[i].name, wsName)) {
                AppLog::logWarn(
                    std::format("syncFromHyprland: failed to install rule for WS {}", wsId));
            }

            if (!m_hypr->workspaceExists(wsId)) {
                // Create upfront, directly on its monitor and already persistent: Hyprland
                // only keeps weak references, so a hidden non-persistent workspace would be
                // destroyed as soon as the call returns.
                // silent=true: suppress per-workspace notifications during batch init.
                const auto created =
                    m_hypr->createWorkspace(wsId, wsName, /*silent=*/true, monitors[i].name,
                                            /*persistent=*/true);

                if (created == -1) {
                    AppLog::logWarn(
                        std::format("syncFromHyprland: failed to create WS {} (VD {} on {})", wsId,
                                    vd.getID(), monitors[i].name));
                    continue;
                }

                AppLog::logTrace(std::format("syncFromHyprland: created WS {} for VD {} on {}",
                                             wsId, vd.getID(), monitors[i].name));
                continue;
            }

            // Pre-existing workspace: make it VDM-managed and place it where it belongs.
            (void)m_hypr->setWorkspacePersistent(wsId, true);
            if (!m_hypr->moveWorkspaceToMonitor(wsId, monitors[i].name, /*silent=*/true)) {
                AppLog::logWarn(std::format("syncFromHyprland: failed to place WS {} on {}", wsId,
                                            monitors[i].name));
            }
        }
    }

    // Mark active desktop (best-effort) from the active monitor + active workspace.
    const auto activeMonId = m_hypr->getActiveMonitorID();
    const auto activeWsId = m_hypr->getActiveWorkspaceID();
    if (!activeMonId.has_value() || activeWsId < 0)
        return true;

    const auto it = std::find_if(monitors.begin(), monitors.end(),
                                 [&](const auto &m) { return m.id == *activeMonId; });
    if (it == monitors.end())
        return true;

    const auto activeSlot = static_cast<size_t>(std::distance(monitors.begin(), it));
    if (const auto desktop = Scheme::desktopForWorkspace(activeWsId, activeSlot, m_workspaceStride,
                                                         m_layout.getVirtualDesktopCount())) {
        m_layout.setActiveVirtualDesktop(*desktop);
        AppLog::logTrace(std::format("syncFromHyprland: active desktop detected as {}", *desktop));
    }

    return true;
}

bool CVirtualDesktopManager::activateVirtualDesktop(int desktopId) {
    if (!m_hypr)
        return false;

    if (desktopId < 1 || desktopId > m_layout.getVirtualDesktopCount()) {
        m_hypr->notify(CHyprlandUtils::NotificationLevel::Warn,
                       std::format("Invalid virtual desktop id {}", desktopId));
        return false;
    }

    const auto monitors = getSortedMonitors();
    if (monitors.empty())
        return false;

    bool ok = true;
    for (size_t i = 0; i < monitors.size(); ++i) {
        const auto wsId = computeWorkspaceIdFor(desktopId, i);
        if (!m_hypr->workspaceExists(wsId)) {
            // Optional name to make debugging easier.
            (void)m_hypr->createWorkspace(wsId, std::format("vd{}:{}", desktopId, monitors[i].name),
                                          /*silent=*/true, monitors[i].name, /*persistent=*/true);
        } else {
            (void)m_hypr->setWorkspacePersistent(wsId, true);
        }

        // Moves the workspace to the monitor if needed, then shows it there without
        // stealing focus from the currently focused monitor.
        ok = m_hypr->switchToWorkspaceOnMonitor(wsId, monitors[i].name) && ok;
    }

    m_layout.setActiveVirtualDesktop(desktopId);
    return ok;
}

std::string CVirtualDesktopManager::toString(bool detailed) const {
    return detailed ? m_layout.toStringDetailed(false) : m_layout.toString(false);
}

} // namespace VDM