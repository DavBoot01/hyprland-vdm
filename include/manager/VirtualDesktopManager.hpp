#pragma once

/**
 * @file VirtualDesktopManager.hpp
 * @brief Orchestrator singleton for the VDM plugin.
 */

#include "core/DesktopsConfig.hpp"
#include "core/Layout.hpp"
#include "core/WorkspaceScheme.hpp"
#include "hypr/HyprlandUtils.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace VDM {

/**
 * @brief Main plugin orchestrator.
 *
 * Responsibilities:
 * - Owns the current layout model (CLayout).
 * - Translates high-level actions (activate virtual desktop N) into Hyprland operations
 *   via the CHyprlandUtils façade.
 * - Keeps the model in sync with Hyprland state when requested.
 */
class CVirtualDesktopManager {
public:
    /** @brief Singleton access. */
    static CVirtualDesktopManager &getInstance();

    /**
     * @brief Starts the manager.
     *
     * The settings come from the configuration (vdm.desktops), so the workspaces are set
     * up when the configuration has been (re)loaded: loaded from hyprland.lua, Hyprland
     * reloads it right after loading the plugin; loaded by hand, the plugin asks for it.
     */
    void initialize();

    /** @brief Whether initialize() has been called. */
    bool isInitialized() const { return m_initialized; }

    /** @brief Resets internal state. */
    void shutdown();

    /** @brief Returns the current layout model. */
    const CLayout &getLayout() const { return m_layout; }

    /** @brief Returns the number of managed virtual desktops. */
    int getVirtualDesktopCount() const { return m_layout.getVirtualDesktopCount(); }

    /** @brief Settings in effect (vdm.desktops or the defaults). */
    const SDesktopsConfig &getConfig() const { return m_config; }

    /**
     * @brief Rebuilds bindings in the layout from the current Hyprland state.
     */
    bool syncFromHyprland();

    /**
     * @brief Activates a virtual desktop (best-effort).
     *
     * On multi-monitor setups, maps the virtual desktop to a per-monitor workspace id
     * using the configured stride and switches each monitor to its target workspace.
     */
    bool activateVirtualDesktop(int desktopId);

    /**
     * @brief Debug representation of the current manager state.
     */
    std::string toString(bool detailed = false) const;

private:
    CVirtualDesktopManager() = default;
    ~CVirtualDesktopManager() = default;

    CVirtualDesktopManager(const CVirtualDesktopManager &) = delete;
    CVirtualDesktopManager &operator=(const CVirtualDesktopManager &) = delete;
    CVirtualDesktopManager(CVirtualDesktopManager &&) = delete;
    CVirtualDesktopManager &operator=(CVirtualDesktopManager &&) = delete;

    bool m_initialized = false;
    int m_workspaceStride = Scheme::DEFAULT_STRIDE;
    CHyprlandUtils *m_hypr = nullptr;
    CLayout m_layout;

    // Hyprland wipes workspace rules on config reload; re-sync to re-install ours.
    CHyprSignalListener m_configReloadListener;
    CHyprSignalListener m_configPreReloadListener;
    uint64_t m_pendingReload = 0;

    SDesktopsConfig m_config;
    bool m_configApplied = false;

    /** @brief Applies the declarations of the parse that just ended, then re-syncs. */
    void applyConfig();

    // Outputs enabled/disabled, including the first ones when the plugin is loaded from the
    // configuration before any output exists.
    std::vector<CHyprSignalListener> m_monitorListeners;
    uint64_t m_pendingSync = 0;

    /** @brief Coalesces resyncs requested from Hyprland handlers into one, run later. */
    void scheduleSync();

    std::vector<CHyprlandUtils::MonitorInfo> getSortedMonitors() const;
    CHyprlandUtils::WorkspaceId computeWorkspaceIdFor(int desktopId, size_t monitorIndex) const;
};

} // namespace VDM