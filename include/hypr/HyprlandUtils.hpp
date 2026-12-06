#pragma once

/**
 * @file HyprlandUtils.hpp
 * @brief Hyprland façade used by the plugin.
 *
 * This header is intentionally small and stable.
 * All direct interactions with Hyprland internals (e.g. compositor globals,
 * internal structs/classes) should live in the corresponding implementation
 * file, so the rest of the plugin stays insulated from Hyprland internal API
 * changes.
 */

#include <hyprland/src/plugins/PluginAPI.hpp>

#include "core/DesktopProperties.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace VDM {

/**
 * @brief Hyprland façade.
 *
 * Goal: keep all direct interactions with Hyprland internals (e.g. compositor
 * globals, internal types) inside the .cpp.
 *
 * The rest of the plugin should only depend on this header and on stable
 * PluginAPI surface.
 *
 * @note This type is a process-wide singleton accessed via get().
 * @note Intended usage is from Hyprland's main thread.
 */
class CHyprlandUtils final {
public:
    using WorkspaceId = int64_t;
    using MonitorId = int64_t;

    /**
     * @brief Workspace snapshot information.
     */
    struct WorkspaceInfo {
        WorkspaceId id;
        std::string name;
        std::string monitorName;
        MonitorId monitorID;
        int32_t windowCount;
        bool isActive;
        bool hasFullscreen;
    };

    /**
     * @brief Monitor snapshot information.
     */
    struct MonitorInfo {
        MonitorId id;
        std::string name; ///< width/height/x/y below are logical (after scale and transform).
        std::string description;
        int32_t width;
        int32_t height;
        float refreshRate;
        int32_t x;
        int32_t y;
        double scale = 1;
        int transform = 0; ///< wl_output_transform, 0..7.
        double reservedTop = 0, reservedRight = 0, reservedBottom = 0, reservedLeft = 0;
        WorkspaceId activeWorkspaceID;
        std::string activeWorkspaceName;
        std::vector<WorkspaceId> workspaces;
    };

    /**
     * @brief Layout information.
     */
    struct LayoutInfo {
        std::string name;
        std::string description;
    };

    /**
     * @brief Notification severity level.
     */
    enum class NotificationLevel {
        Info,
        Warn,
        Error,
    };

    /**
     * @brief Returns the singleton instance.
     */
    static CHyprlandUtils &get();

    /**
     * @brief Initializes the façade with the plugin handle.
     * @param handle Handle provided by Hyprland in PLUGIN_INIT.
     */
    void initialize(HANDLE handle);

    /**
     * @brief Whether initialize() has been called with a valid handle.
     */
    bool isInitialized() const;

    // Notifications
    // - Prefix and level colors are configurable to keep this façade generic.
    // - If a level color is not configured, notify(level, ...) will be a no-op.
    /**
     * @brief Sets the notification prefix/tag.
     *
     * Example: "[VDM]".
     *
     * @note The prefix is prepended to notifications emitted via notify(). If the
     * prefix is empty, the message is emitted as-is.
     */
    void setNotificationPrefix(std::string_view prefix);

    /**
     * @brief Returns the current notification prefix/tag.
     */
    std::string_view getNotificationPrefix() const;

    /**
     * @brief Configures the colors used by notify(NotificationLevel, ...).
     *
     * @note If a level color is not configured (std::nullopt), notifications for
     * that level are suppressed (no-op).
     */
    void setNotificationColors(std::optional<CHyprColor> info, std::optional<CHyprColor> warn,
                               std::optional<CHyprColor> error);

    /**
     * @brief Emits a notification with an explicit color.
     * @param message Notification message.
     * @param color Notification color.
     * @param durationMs Duration in milliseconds.
     */
    void notify(std::string_view message, const CHyprColor &color, int durationMs = 3000) const;

    /**
     * @brief Emits a notification with a configured per-level color.
     *
     * If the color for the requested level is not configured, this is a no-op.
     *
     * @param level Notification level.
     * @param message Notification message.
     * @param durationMs Duration in milliseconds.
     */
    void notify(NotificationLevel level, std::string_view message, int durationMs = 3000) const;

    // Workspace operations
    /**
     * @brief Creates a workspace.
     * @param id Optional explicit workspace id. If not provided, the next available id is used.
     * @param name Optional name. If empty, a default name is used.
     * @param silent If true, suppresses the success notification (errors are still reported).
     * @param monitorSelector Monitor to create the workspace on (name or numeric id).
     *        If empty, the focused monitor is used. Workspace rules binding the id to a
     *        monitor take precedence.
     * @param persistent If true, the workspace is made persistent before the call returns.
     *        Hyprland only holds weak references to workspaces, so a non-persistent
     *        workspace that is not shown on any monitor is destroyed right away.
     * @return The created workspace id on success, or -1 on failure.
     */
    WorkspaceId createWorkspace(std::optional<WorkspaceId> id = std::nullopt,
                                std::string_view name = "", bool silent = false,
                                std::string_view monitorSelector = "", bool persistent = false);

    /**
     * @brief Deletes a workspace.
     *
     * @note Deletion may be refused if the workspace contains windows or is active.
     */
    bool deleteWorkspace(WorkspaceId id);

    /**
     * @brief Switches to a workspace. If it doesn't exist, it may be created.
     */
    bool switchToWorkspace(WorkspaceId id);

    /**
     * @brief Switches a specific monitor to a workspace.
     *
     * This is useful when orchestrating multi-monitor virtual desktops.
     *
     * @param workspaceID Workspace id.
     * @param monitorSelector Monitor selector: either monitor name or numeric id string.
     * @return true on success.
     */
    bool switchToWorkspaceOnMonitor(WorkspaceId workspaceID, std::string_view monitorSelector);

    /**
     * @brief Moves a workspace to a monitor.
     * @param workspaceID Workspace id.
     * @param monitorSelector Monitor selector: either monitor name or numeric id string.
     * @param silent If true, suppresses the success notification (errors are still reported).
     */
    bool moveWorkspaceToMonitor(WorkspaceId workspaceID, std::string_view monitorSelector,
                                bool silent = false);

    /**
     * @brief Renames a workspace.
     */
    bool renameWorkspace(WorkspaceId id, std::string_view newName);

    /**
     * @brief Marks a workspace as persistent/permanent (best-effort).
     *
     * Some Hyprland versions support a persistent flag on workspaces which prevents
     * automatic cleanup of empty/inactive workspaces.
     *
     * @param id Workspace id.
     * @param persistent Whether the workspace should be persistent.
     * @return true if the workspace was found and the operation was applied (or not needed).
     */
    bool setWorkspacePersistent(WorkspaceId id, bool persistent = true);

    /**
     * @brief Installs (or updates) a plugin-owned workspace rule
     *        `workspace = <id>, monitor:<monitorName>, persistent:true`.
     *
     * Since Hyprland 0.57, workspace rules are the source of truth for persistence:
     * every config reload / monitor change downgrades persistent workspaces that no
     * rule marks persistent. A rule is therefore the only durable way to keep
     * plugin-managed workspaces alive and bound to their monitor.
     *
     * Rules are wiped on config reload: callers must re-apply them from
     * onConfigReloaded().
     *
     * @param defaultName Name Hyprland gives the workspace when it creates it itself.
     * @param properties The desktop's properties (v0.9): the rule carries the fields that are
     *        set and none of the others. When they change, Hyprland's layouts and windows are
     *        refreshed (once, however many rules changed before the next frame).
     * @return true if the rule is installed.
     */
    bool setManagedWorkspaceRule(WorkspaceId id, std::string_view monitorName,
                                 std::string_view defaultName = "",
                                 const VDM::SDesktopProperties &properties = {});

    /**
     * @brief Disables every rule installed by setManagedWorkspaceRule() and drops the
     *        persistence of the corresponding workspaces.
     *
     * Empty, hidden workspaces are then destroyed by Hyprland; workspaces holding
     * windows or shown on a monitor stay until they are no longer referenced.
     */
    void releaseManagedWorkspaceRules();

    /** @brief As releaseManagedWorkspaceRules(), for one workspace. */
    void releaseManagedWorkspaceRule(WorkspaceId id);

    /** @brief Addresses of the mapped windows on workspace @p id. */
    std::vector<std::string> getWindowsOnWorkspace(WorkspaceId id) const;

    /** @brief Window snapshot; geometry in logical pixels, layout coordinates. */
    struct WindowInfo {
        std::string address; ///< "0x…", as hyprctl clients prints it.
        std::string appClass;
        std::string title;
        std::string initialClass; ///< Class and title at the first map (window rules match them).
        std::string initialTitle;
        WorkspaceId workspace = -1; ///< -1 for named or special workspaces.
        bool special = false;
        std::string workspaceName; ///< As Hyprland addresses it: "3", "special:vdm-3-term".
        std::string monitor;
        double x = 0, y = 0, w = 0, h = 0;
        bool floating = false;
        bool pinned = false;
        int fullscreen = 0;             ///< 0 none, 1 maximized, 2 fullscreen.
        std::vector<std::string> group; ///< Addresses of its window group; empty if none.
        int focus = -1;                 ///< Position in the focus history, 0 = most recent.
    };

    /** @brief Mapped window with this canonical address ("0x…"). */
    std::optional<WindowInfo> getWindow(std::string_view address) const;

    /** @brief Window with keyboard focus. */
    std::optional<WindowInfo> getFocusedWindow() const;

    /** @brief Moves a window to a numbered workspace without following it. */
    bool moveWindowToWorkspace(std::string_view address, WorkspaceId workspace) const;

    /** @brief Sets a window's fullscreen mode: 0 none, 1 maximized, 2 fullscreen. */
    bool setWindowFullscreen(std::string_view address, int mode) const;

    /**
     * @brief Pins or unpins a window, as Hyprland's pin: a pinned window is on every workspace
     *        of its output. Hyprland pins only floating windows that are not fullscreen.
     */
    bool setWindowPinned(std::string_view address, bool pinned) const;

    /** @brief Sets a floating window's position and size (layout coordinates). */
    bool setWindowGeometry(std::string_view address, double x, double y, double w, double h) const;

    /**
     * @brief Exchanges the places of two windows in the layout, on the same workspace or on
     *        different ones, as Hyprland's swapwindow does but without moving the cursor.
     */
    bool swapWindows(std::string_view a, std::string_view b) const;

    /** @brief Gives a window keyboard focus, as Hyprland's focuswindow does. */
    bool focusWindow(std::string_view address) const;

    /** @brief A connected display, enabled or not (headless and fallback outputs excluded). */
    struct ConnectedOutput {
        std::string connector;
        std::string make, model, serial;
        int preferredWidth = 0, preferredHeight = 0;
        std::optional<double> preferredRefresh; ///< Hz, of the preferred mode.
        bool enabled = false;
        // The current state, as `hyprctl monitors` shows it (docs/design.md, Capturing a layout).
        int pixelWidth = 0, pixelHeight = 0; ///< Of the current mode.
        double refresh = 0;                  ///< Hz.
        double scale = 1;                    ///< The float Hyprland uses, in its shortest form.
        int transform = 0;
        bool vrr = false; ///< Adaptive sync on now.
        int x = 0, y = 0; ///< Logical position.
        std::optional<std::string> mirrorOf; ///< Connector it mirrors.
    };

    /** @brief Every connected display. */
    std::vector<ConnectedOutput> getConnectedOutputs() const;

    /** @brief A monitor rule the plugin installs for one connector. */
    struct MonitorRuleSpec {
        std::string connector;
        bool disabled = false;
        std::string mode = "preferred";
        double scale = 0; ///< 0: auto
        int transform = 0;
        std::optional<int> vrr;
        int x = 0, y = 0;
        std::optional<std::string> mirrorOf; ///< connector
    };

    /**
     * @brief Replaces the plugin's monitor rules with @p rules and lets Hyprland apply them
     *        before the next frame (one modeset per changed output; none if nothing changed).
     *
     * The rules are appended after the configuration's, so they win; the user's rules for
     * the same connectors are kept and come back when the plugin's are removed.
     * @return Errors of rules Hyprland's parser refused (those rules are skipped).
     */
    std::vector<std::string> setPluginMonitorRules(const std::vector<MonitorRuleSpec> &rules) const;

    /** @brief Removes the plugin's monitor rules; outputs return to the user's configuration. */
    void clearPluginMonitorRules() const;

    /** @brief A workspace rule of the user's configuration. */
    struct UserWorkspaceRule {
        std::string workspace; ///< Selector as written: "3", "r[1-10]", "name:mail", …
        std::string monitor;
        std::optional<std::string> defaultName;
        bool persistent = false;
    };

    /** @brief Enabled workspace rules that the plugin does not own. */
    std::vector<UserWorkspaceRule> getUserWorkspaceRules() const;

    /**
     * @brief Subscribes to Hyprland config reloads.
     *
     * The callback runs right after the config (and its workspace rules) has been
     * re-parsed, before Hyprland's deferred persistence reconciliation.
     *
     * @return Listener handle: the subscription ends when it is destroyed.
     */
    [[nodiscard]] CHyprSignalListener onConfigReloaded(std::function<void()> callback) const;

    /**
     * @brief Subscribes to outputs being enabled or disabled (Hyprland's monitor.added and
     *        monitor.removed), including hot-plug and the first outputs at startup.
     *
     * The callback runs inside Hyprland's handler, while the monitor list may still be
     * changing: defer real work with doLater().
     *
     * @return Listener handles: the subscriptions end when they are destroyed.
     */
    [[nodiscard]] std::vector<CHyprSignalListener>
    onMonitorsChanged(std::function<void()> callback) const;

    /**
     * @brief Subscribes to the start of a configuration reload, before the file is parsed.
     * @return Listener handle: the subscription ends when it is destroyed.
     */
    [[nodiscard]] CHyprSignalListener onConfigPreReload(std::function<void()> callback) const;

    // Lua configuration
    /** @brief Registers @p fn as hl.plugin.vdm.<name>; removed by Hyprland on unload. */
    bool addLuaFunction(const std::string &name, int (*fn)(lua_State *)) const;

    /** @brief Whether Hyprland is parsing the configuration file right now. */
    bool isParsingConfig() const;

    /**
     * @brief Reports a configuration error: shown in Hyprland's error overlay while the
     *        configuration is parsed, as a notification otherwise. Never interrupts the parse.
     */
    void reportConfigError(std::string message) const;

    /**
     * @brief Subscribes to a workspace becoming the active one of its output (Hyprland's
     *        workspace.active), whoever caused it. Numbered workspaces only.
     *
     * The callback runs inside Hyprland's handler: defer real work with doLater().
     */
    [[nodiscard]] CHyprSignalListener onWorkspaceActivated(
        std::function<void(WorkspaceId, const std::string &monitor)> callback) const;

    /**
     * @brief Subscribes to changes of windows that may concern workspaces: a window opens,
     *        closes, moves between workspaces, changes floating, fullscreen or group state,
     *        and output layout changes. @p callback gets the numbered workspaces involved
     *        (possibly none). Runs inside Hyprland's handlers.
     */
    [[nodiscard]] std::vector<CHyprSignalListener>
    onWindowsChanged(std::function<void(std::vector<WorkspaceId>)> callback) const;

    /**
     * @brief Subscribes to displays being connected (monitor.newMon, before Hyprland
     *        configures them: a monitor rule installed in the callback drives the first
     *        modeset) and disconnected (monitor.destroyMon). The argument is the connector.
     */
    [[nodiscard]] std::vector<CHyprSignalListener>
    onOutputsPlugged(std::function<void(const std::string &)> connected,
                     std::function<void(const std::string &)> disconnected) const;

    /** @brief Subscribes to output layout changes (monitor.layoutChanged). */
    [[nodiscard]] CHyprSignalListener onOutputLayoutChanged(std::function<void()> callback) const;

    /** @brief Handlers of touchpad swipes; each returns true to cancel the event. */
    struct SwipeHandlers {
        std::function<bool(unsigned fingers)> begin;
        std::function<bool(double dx, double dy)> update;
        std::function<bool(bool cancelled)> end;
    };

    /**
     * @brief Subscribes to touchpad swipes. A cancelled event reaches neither Hyprland's own
     *        gestures nor the client under the cursor.
     */
    [[nodiscard]] std::vector<CHyprSignalListener> onSwipe(SwipeHandlers handlers) const;

    /**
     * @brief Hands a held swipe back to Hyprland: replays its begin and @p updates as if
     *        they had just happened. onSwipe handlers are not called for the replay.
     */
    void replaySwipe(unsigned fingers, const std::vector<std::pair<double, double>> &updates) const;

    /**
     * @brief Follows the lid switch: @p callback(closed) for every change reported by a
     *        switch device of type lid, including devices added later. Destroying the handle
     *        stops it.
     */
    [[nodiscard]] std::shared_ptr<void> onLidSwitch(std::function<void(bool closed)> callback) const;

    /** @brief Schedules Hyprland's monitor rule reload and a frame on every output for it. */
    void scheduleMonitorReload() const;

    /** @brief Lid state from ACPI (/proc/acpi/button/lid/<any>/state): nullopt if unknown. */
    static std::optional<bool> readLidState();

    /** @brief Posts "<event>>><data>" on socket2. @p data must be a single line. */
    void postSocket2(const std::string &event, const std::string &data) const;

    /** @brief Handle of a timer: destroying it cancels the timer. */
    /** @brief This Hyprland instance's signature (HYPRLAND_INSTANCE_SIGNATURE). */
    std::string instanceSignature() const;

    using TimerHandle = std::shared_ptr<void>;

    /**
     * @brief A timer on Hyprland's event loop calling @p fn, disarmed until armTimer().
     *        Destroying the handle cancels and unregisters it.
     */
    [[nodiscard]] TimerHandle makeTimer(std::function<void()> fn) const;

    /** @brief Fires the timer once in @p ms milliseconds (re-arming moves the deadline). */
    void armTimer(const TimerHandle &timer, int ms) const;

    /** @brief Whether the timer is waiting to fire. */
    bool isTimerArmed(const TimerHandle &timer) const;

    // Window rules (application rules)

    /** @brief Handle of a window rule registered by addWindowRule() or spawnPlaced(). */
    using WindowRuleHandle = std::shared_ptr<void>;

    /** @brief Whether @p key is a match property of hl.window_rule ("class", "title", …). */
    bool isWindowMatchProperty(std::string_view key) const;

    /**
     * @brief Registers a window rule with @p match and the effect `workspace <workspace>`
     *        ("104 silent", "3"), at the end of Hyprland's list (it wins over earlier ones).
     *
     * The rule is built by Hyprland, so its memory stays Hyprland's after the plugin unloads.
     * Hyprland drops every window rule on configuration reload: register again afterwards.
     * @return The handle, or the reason Hyprland refused the rule.
     */
    std::expected<WindowRuleHandle, std::string>
    addWindowRule(const std::vector<std::pair<std::string, std::string>> &match,
                  const std::string &workspace) const;

    /**
     * @brief Registers a window rule with @p match and the effect `tag +<tag>`, at the end of
     *        Hyprland's list; as addWindowRule().
     */
    std::expected<WindowRuleHandle, std::string>
    addTagRule(const std::vector<std::pair<std::string, std::string>> &match,
               const std::string &tag) const;

    /** @brief Removes a rule registered by addWindowRule() or spawnPlaced(). */
    void removeWindowRule(const WindowRuleHandle &rule) const;

    /** @brief Whether the mapped window @p address matches @p rule. */
    bool windowMatchesRule(const WindowRuleHandle &rule, std::string_view address) const;

    /** @brief Addresses of every mapped window. */
    std::vector<std::string> getMappedWindows() const;

    /**
     * @brief Runs @p command with /bin/sh -c and registers an exec rule (one minute) that
     *        puts the windows of that process on `workspace <workspace>`.
     * @return The process id and the rule, or nullopt if the process could not be started.
     */
    std::optional<std::pair<int64_t, WindowRuleHandle>>
    spawnPlaced(const std::string &command, const std::string &workspace) const;

    /**
     * @brief The special workspace open on each output, by connector, as Hyprland addresses it
     *        ("special:vdm-3-term"); outputs without one are left out.
     */
    std::map<std::string, std::string> getOpenSpecialWorkspaces() const;

    /**
     * @brief Toggles special workspace @p name ("special:…") on the focused output, as
     *        Hyprland's toggle_special: created when missing, closed when open there, moved
     *        here when open on another output.
     */
    bool toggleSpecialWorkspace(const std::string &name) const;

    /** @brief Shows special workspace @p name on the output @p connector, created when missing. */
    bool showSpecialWorkspace(const std::string &name, std::string_view connector) const;

    /** @brief Hides the special workspace open on the output @p connector, if any. */
    bool hideSpecialWorkspace(std::string_view connector) const;

    /** @brief Moves a window, silently, to the workspace Hyprland addresses as @p name. */
    bool moveWindowToNamedWorkspace(std::string_view address, const std::string &name) const;

    /** @brief Subscribes to a special workspace opening or closing on an output (its connector). */
    [[nodiscard]] CHyprSignalListener
    onSpecialWorkspaceChanged(std::function<void(const std::string &)> callback) const;

    /** @brief Subscribes to the keyboard focus moving to another output (its connector). */
    [[nodiscard]] CHyprSignalListener
    onFocusedOutputChanged(std::function<void(const std::string &)> callback) const;

    /** @brief Subscribes to windows being mapped (their address), after window rules ran. */
    [[nodiscard]] CHyprSignalListener
    onWindowOpened(std::function<void(const std::string &)> callback) const;

    /**
     * @brief Subscribes to windows moving to another workspace: their address and the
     *        numbered workspace they go to (nullopt: a special or named one). Runs inside
     *        Hyprland's handler, for the plugin's own moves too.
     */
    [[nodiscard]] CHyprSignalListener onWindowMoved(
        std::function<void(const std::string &, std::optional<WorkspaceId>)> callback) const;

    /** @brief Subscribes to windows being closed (their address). */
    [[nodiscard]] CHyprSignalListener
    onWindowClosed(std::function<void(const std::string &)> callback) const;

    /** @brief Lua event argument: a string, an integer or a boolean. */
    using LuaEventArg = std::variant<std::string, int, bool>;

    /** @brief Type of a Lua event argument. */
    enum class eLuaArg { String, Int, Bool };

    /**
     * @brief Registers the Lua event @p name for hl.on(); @p stringArgs[i] says whether
     *        argument i is a string (else an integer). Removed by removeLuaEvents().
     */
    bool addLuaEvent(const std::string &name, std::vector<bool> stringArgs) const;

    /** @brief Registers the Lua event @p name with these argument types. */
    bool addLuaEvent(const std::string &name, const std::vector<eLuaArg> &args) const;

    /** @brief Emits a Lua event registered with addLuaEvent(). */
    void emitLuaEvent(const std::string &name, const std::vector<LuaEventArg> &args) const;

    /**
     * @brief Registers the plugin's Lua events again. Call after every configuration reload.
     *
     * Workaround for Hyprland 0.57: a reload recreates the Lua event handler, which learns
     * plugin events only when they are added, so hl.on() handlers would never be called for
     * events added before the reload.
     */
    void refreshLuaEvents() const;

    /** @brief Unregisters every Lua event of the plugin. */
    void removeLuaEvents() const;

    /**
     * @brief Runs @p fn once, on a later iteration of Hyprland's event loop.
     * @return Id for cancelDoLater(), or 0 if the event loop is not available.
     */
    uint64_t doLater(std::function<void()> fn) const;

    /** @brief Cancels a doLater() call that has not run yet. 0 is ignored. */
    void cancelDoLater(uint64_t id) const;

    // Query operations
    /**
     * @brief Returns information about all workspaces.
     */
    std::vector<WorkspaceInfo> getAllWorkspaces() const;

    /**
     * @brief Returns information about a workspace.
     */
    std::optional<WorkspaceInfo> getWorkspaceInfo(WorkspaceId id) const;

    /**
     * @brief Returns the active workspace id for the current/active monitor.
     * @return Active workspace id or -1 if not available.
     */
    WorkspaceId getActiveWorkspaceID() const;

    /**
     * @brief Lists workspaces on a monitor.
     * @param monitorSelector Monitor selector: either monitor name or numeric id string.
     */
    std::vector<WorkspaceId> getWorkspacesOnMonitor(std::string_view monitorSelector) const;

    // Monitor operations
    /**
     * @brief Returns information about all monitors.
     */
    std::vector<MonitorInfo> getAllMonitors() const;

    /**
     * @brief Returns information about one monitor.
     * @param monitorSelector Monitor selector: either monitor name or numeric id string.
     */
    std::optional<MonitorInfo> getMonitorInfo(std::string_view monitorSelector) const;

    /**
     * @brief Returns the active monitor id.
     */
    std::optional<MonitorId> getActiveMonitorID() const;

    /** @brief Connector name of the output with keyboard focus. */
    std::optional<std::string> getFocusedMonitorName() const;

    /**
     * @brief Returns the number of monitors.
     */
    size_t getMonitorCount() const;

    // Layout operations
    /**
     * @brief Returns current layout name.
     */
    std::string getCurrentLayout() const;

    /**
     * @brief Returns a list of available layouts.
     */
    std::vector<std::string> getAvailableLayouts() const;

    /**
     * @brief Returns information about the current layout.
     */
    LayoutInfo getLayoutInfo() const;

    // Utility
    /**
     * @brief Checks whether a workspace exists.
     */
    bool workspaceExists(WorkspaceId id) const;

    /**
     * @brief Returns the next available workspace id.
     */
    WorkspaceId getNextAvailableWorkspaceID() const;

    /**
     * @brief Returns total number of windows across all workspaces.
     */
    size_t getTotalWindowCount() const;

private:
    CHyprlandUtils() = default;

    HANDLE m_hHandle = nullptr;

    std::string m_notificationPrefix;
    std::optional<CHyprColor> m_infoColor;
    std::optional<CHyprColor> m_warnColor;
    std::optional<CHyprColor> m_errorColor;

    // Prevent copying
    CHyprlandUtils(const CHyprlandUtils &) = delete;
    CHyprlandUtils &operator=(const CHyprlandUtils &) = delete;
};

} // namespace VDM
