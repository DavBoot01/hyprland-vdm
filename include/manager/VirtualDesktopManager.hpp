#pragma once

/**
 * @file VirtualDesktopManager.hpp
 * @brief Orchestrator singleton for the VDM plugin.
 */

#include "core/AppRules.hpp"
#include "core/Capture.hpp"
#include "core/Commands.hpp"
#include "core/DesktopModel.hpp"
#include "core/DesktopsConfig.hpp"
#include "core/Geometry.hpp"
#include "core/Homes.hpp"
#include "core/MonitorConfig.hpp"
#include "core/Places.hpp"
#include "core/Scratchpads.hpp"
#include "core/Selection.hpp"
#include "core/Session.hpp"
#include "core/Sticky.hpp"
#include "core/Swipe.hpp"
#include "core/WorkspaceScheme.hpp"
#include "hypr/HyprlandUtils.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

namespace VDM {

/**
 * @brief Main plugin orchestrator.
 *
 * Responsibilities:
 * - Owns the desktop model (CDesktopModel).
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
     * up when the configuration has been reloaded: Hyprland reloads it after loading any
     * plugin, by hand or from hyprland.lua.
     */
    void initialize();

    /** @brief Whether the desktops are set up (configuration applied, outputs present). */
    bool isReady() const { return m_configApplied && !m_model.slots().empty(); }

    /** @brief Whether initialize() has been called. */
    bool isInitialized() const { return m_initialized; }

    /** @brief Resets internal state. */
    void shutdown();

    /** @brief Desktops, slots and groups. */
    const CDesktopModel &getModel() const { return m_model; }

    /** @brief Returns the number of managed virtual desktops. */
    int getVirtualDesktopCount() const { return m_model.count(); }

    /** @brief vdm.output declarations in effect. */
    const std::vector<SOutputDecl> &getOutputDecls() const { return m_outputDecls; }

    /** @brief The current profile selection, if outputs or profiles are declared. */
    const std::optional<SSelection> &getSelection() const { return m_selection; }

    /** @brief Declared profiles in declaration order, with whether each can be used now. */
    std::vector<std::pair<std::string, bool>> getProfileChoices() const;

    /** @brief Homes of the windows merged away from their display (restore). */
    const CHomeBook &getHomes() const { return m_homes; }

    /** @brief The lid as the plugin uses it, when an output is declared with lid = true. */
    struct SLidState {
        std::string output; ///< The declaration name.
        bool closed = false;
        std::string source; ///< "device", "acpi" or "manual"
    };
    std::optional<SLidState> getLid() const;

    /** @brief Whether the plugin counts the lid as closed now (false without a lid output). */
    bool lidClosed() const;

    /**
     * @brief vdctl layout (docs/design.md, Capturing a layout): "edit" suspends selection and
     *        the override warning while the user arranges the displays with other tools;
     *        "cancel" ends it and applies the selection again.
     */
    Result<void> layoutAction(const std::string &action);

    /** @brief Whether the displays are being arranged by hand (vdctl layout edit). */
    bool editingLayout() const { return m_editingLayout; }

    /** @brief vdprofile capture: the profile @p name for the displays as they are now. */
    SCapture captureLayout(const std::string &name) const;

    /** @brief Settings in effect (vdm.desktops or the defaults). */
    const SDesktopsConfig &getConfig() const { return m_model.config(); }

    /**
     * @brief Makes Hyprland match the model: outputs become slots, every workspace of every
     *        managed slot exists, is persistent and lives on its output.
     */
    bool syncFromHyprland();

    /**
     * @brief Switches a group to a desktop.
     *
     * The group is @p group, else the group of @p output, else the focused output's group,
     * else "main". Every slot of the group shows its workspace of the desktop, all in this
     * call; keyboard focus and the cursor stay where they are.
     *
     * @param explicitSwitch vdctl or vdm.switch: desktops.back_and_forth applies.
     * @return true if something changed, false for the desktop already shown.
     */
    Result<bool> switchDesktop(const SDesktopTarget &target,
                               const std::optional<std::string> &group,
                               const std::optional<std::string> &output,
                               std::string_view cause = "plugin", bool explicitSwitch = false);

    /**
     * @brief Moves a window to a desktop, on its own slot or the given one.
     *
     * Floating windows keep their position relative to the output (scaled), or go to x/y.
     */
    Result<void> moveWindow(const SMoveRequest &request);

    /**
     * @brief Focuses a window, first switching its group to the window's desktop when that
     *        desktop is not shown. The only operation that moves focus to another output.
     */
    Result<void> focusWindow(const std::string &address);

    /**
     * @brief Exchanges two tiled windows on managed workspaces (same or different workspace).
     *
     * Errors: unknown or malformed address; a floating, fullscreen or maximized window, or one
     * on an unmanaged or special workspace (not_applicable). A window with itself: nothing.
     */
    Result<void> swapWindows(const std::string &a, const std::string &b);

    /** @brief Renames a desktop and its workspaces on every lane, until the next reload. */
    Result<void> renameDesktop(int desktop, const std::string &name);

    /** @brief Sets or resets a desktop's properties until the next reload (v0.9): the rules
     *         of its workspaces on every lane change, and Hyprland lays them out again. */
    Result<void> desktopProperties(const SPropertiesCommand &command);

    /** @brief The scratchpads declared with vdm.scratchpad (v0.10). */
    const std::vector<SScratchpadSpec> &getScratchpads() const { return m_scratchpads; }

    /** @brief The plugin's scratchpads open now, by connector. */
    std::map<std::string, SScratchpadRef> openScratchpads() const;

    /** @brief The windows in the plugin's scratchpads, by scratchpad. */
    std::map<SScratchpadRef, std::vector<std::string>> scratchpadWindows() const;

    /** @brief vdctl scratchpad toggle|move on the current desktop (docs/design.md, Scratchpads). */
    Result<void> scratchpadAction(const SScratchpadCommand &command);

    /** @brief vdctl sticky on|off|toggle (docs/design.md, Sticky windows). */
    Result<void> stickyAction(const SStickyCommand &command);

    /** @brief The addresses of the sticky windows (v0.11). */
    const std::set<std::string> &stickyWindows() const { return m_sticky; }

    /**
     * @brief Adds a desktop at the end: its workspaces on every managed lane, adopted with
     *        their windows if they exist. Nothing switches, focus does not move.
     * @return The new desktop's number.
     *
     * Errors: already max desktops (not_applicable); a name in use (bad_argument).
     */
    Result<int> createDesktop(const std::optional<std::string> &name);

    /**
     * @brief Removes a desktop (nullopt: the active desktop of the focused output's group):
     *        its windows go to the previous desktop, the following desktops move down by one
     *        on every lane (see docs/design.md, Dynamic desktops).
     *
     * Errors: already min desktops (not_applicable); no such desktop (not_found).
     */
    Result<void> destroyDesktop(std::optional<int> desktop);

    /**
     * @brief Called by the Lua configuration functions after a valid declaration: installs
     *        the monitor rules of the declarations so far, so that Hyprland, which applies
     *        monitor rules right after the parse, already uses the plugin's.
     */
    void onMonitorDeclarations();

    /** @brief Runs any runtime operation now. */
    Result<void> execute(const SVdctlCommand &command);

    /** @brief An application rule and where it currently places windows. */
    struct SInstalledRule {
        SAppRule rule;
        std::optional<SPlacement> placement; ///< nullopt: suspended (see resolvePlacement)
        std::string error;                   ///< why Hyprland refused it, if it did
        CHyprlandUtils::WindowRuleHandle handle;
    };

    /** @brief Application rules in effect, in declaration order. */
    const std::vector<SInstalledRule> &getAppRules() const { return m_appRules; }

    /** @brief Runs a command whose windows go to a desktop (vdm.exec, vdctl exec). */
    Result<void> execPlaced(const SExecCommand &command);

    /**
     * @brief Moves open windows (all, or @p window) that match an application rule to the
     *        rule's workspace, silently; the last matching rule wins.
     *
     * Errors: unknown window; a given window no rule matches (not_applicable).
     */
    Result<void> applyRules(const std::optional<std::string> &window);

    /** @brief The session file, empty with persist off or no place to write it. */
    const std::filesystem::path &getSessionPath() const { return m_sessionPath; }

    /** @brief Writes the session now if it changed (@p force: in any case). */
    void writeSession(bool force = false);

    /** @brief vdctl session: "save" writes now, "forget" drops the places still waiting. */
    Result<void> sessionAction(const std::string &action);

    /** @brief What vdsession and vdstatus.session report: the file, its state, the places. */
    nlohmann::json sessionStatus() const;

    /** @brief Commands waiting for a transition to end, at most. */
    static constexpr size_t MAX_QUEUED = 32;

    /**
     * @brief Entry point of vdctl and the Lua runtime functions.
     *
     * Outside transitions the command runs now. During a transition (outputs changed and
     * the state not updated yet) it is queued and runs, in arrival order, once the
     * transition ends; a queued command that then fails is reported as a notice.
     *
     * @return true if queued. Errors: not_ready before the first setup or when the queue is
     *         full, and any error of an immediate run.
     */
    Result<bool> submit(const SVdctlCommand &command);

private:
    CVirtualDesktopManager() = default;
    ~CVirtualDesktopManager() = default;

    CVirtualDesktopManager(const CVirtualDesktopManager &) = delete;
    CVirtualDesktopManager &operator=(const CVirtualDesktopManager &) = delete;
    CVirtualDesktopManager(CVirtualDesktopManager &&) = delete;
    CVirtualDesktopManager &operator=(CVirtualDesktopManager &&) = delete;

    bool m_initialized = false;
    CHyprlandUtils *m_hypr = nullptr;
    CDesktopModel m_model;

    // Hyprland wipes workspace rules on config reload; re-sync to re-install ours.
    CHyprSignalListener m_configReloadListener;
    CHyprSignalListener m_configPreReloadListener;

    bool m_configApplied = false;

    // Monitor profiles: declarations in effect and the last selection.
    std::vector<SOutputDecl> m_outputDecls;
    std::vector<SProfileDecl> m_profileDecls;
    SDefaultsConfig m_defaults;
    std::optional<SSelection> m_selection;
    std::optional<std::string> m_forcedProfile; ///< vdm.use_profile / vdctl profile

    /** @brief Forces profile @p name ("auto": back to automatic selection). */
    Result<void> useProfile(const std::string &name);

    /** @brief Connected displays in the form the selection takes. */
    std::vector<SConnectedOutput> connectedOutputs() const;

    /**
     * @brief Selects a profile for the connected displays and installs the monitor rules.
     *        Without any output or profile declared, the plugin installs no monitor rule.
     */
    void applySelection();

    /** @brief Selection for the given declarations, with its monitor rules installed. */
    std::optional<SSelection> installSelection(const std::vector<SOutputDecl> &outputs,
                                               const std::vector<SProfileDecl> &profiles,
                                               const SDefaultsConfig &defaults, bool report);

    /** @brief Applies the declarations of the parse that just ended, then re-syncs. */
    void applyConfig();

    // Outputs enabled/disabled, including the first ones when the plugin is loaded from the
    // configuration before any output exists.
    std::vector<CHyprSignalListener> m_monitorListeners;
    uint64_t m_pendingSync = 0;

    // Native workspace changes (keybinds, hyprctl dispatch, bars) on managed workspaces.
    CHyprSignalListener m_workspaceActiveListener;
    bool m_applying = false; ///< The plugin itself is changing workspaces: ignore the events.
    uint64_t m_pendingFollow = 0;
    std::string m_followGroup;
    int m_followDesktop = 0;

    /** @brief A managed workspace became active without the plugin: the group follows. */
    void onWorkspaceActivated(Scheme::WorkspaceId workspace, const std::string &monitor);

    /** @brief Whether every slot of @p group shows its workspace of @p desktop. */
    bool groupShows(std::string_view group, int desktop) const;

    // vdm.windows: workspaces touched since the first change, posted 50 ms later.
    std::vector<CHyprSignalListener> m_windowListeners;
    std::set<Scheme::WorkspaceId> m_touchedWorkspaces;
    CHyprlandUtils::TimerHandle m_windowsTimer;

    /** @brief Last layout reported by vdm.layout (slots, groups, geometry). */
    nlohmann::json m_lastLayout;

    /** @brief Window changes from Hyprland: collect managed workspaces, post vdm.windows. */
    void onWindowsChanged(const std::vector<Scheme::WorkspaceId> &workspaces);

    /** @brief Desktops as [{index, name}], for vdm.desktops. */
    nlohmann::json desktopList() const;

public:
    /** @brief Every managed output's wallpaper, as vdm.wallpapers lists it:
     *         [{connector, output, desktop, wallpaper}] (v0.9). */
    nlohmann::json wallpaperList() const;

private:
    /** @brief Posts vdm.wallpapers when an output's wallpaper is not the one last posted. */
    void postWallpapersIfChanged();
    /// The list last posted with vdm.wallpapers (null: none yet since load).
    nlohmann::json m_lastWallpapers;

    /** @brief Posts vdm.desktops: the list, count, cause and the desktop concerned. */
    void postDesktops(std::string_view cause, std::optional<int> desktop) const;

    /** @brief Adds a desktop at the end (create, spare); no dynamic refusal. */
    Result<int> addDesktop(const std::optional<std::string> &name, std::string_view cause);

    /** @brief Removes a desktop and renumbers the following ones (destroy, spare). */
    Result<void> removeDesktop(int desktop, std::string_view cause);

    /** @brief empty[d - 1]: no window (pinned ones aside) on desktop d of any active lane. */
    std::vector<bool> desktopEmptiness() const;

    /** @brief Desktops shown on an output, active desktops of the groups included. */
    std::set<int> shownDesktops() const;

    /**
     * @brief Spare desktops (dynamic): adds at once, removes after dynamic.shrink_delay_ms
     *        without changes (@p shrinkNow: the delay is over).
     */
    void evaluateSpare(bool shrinkNow = false);
    CHyprlandUtils::TimerHandle m_shrinkTimer;
    bool m_inSpare = false;             ///< evaluateSpare is running: no nested evaluation.

    std::vector<SVdctlCommand> m_queue; ///< Commands received during a transition.

    /** @brief Whether the state is changing and commands must wait. */
    bool inTransition() const {
        return m_pendingSync != 0 || m_hypr->isTimerArmed(m_debounceTimer);
    }

    // Hot-plug: provisional rule at connection, full selection after the debounce.
    std::vector<CHyprSignalListener> m_plugListeners;
    CHyprlandUtils::TimerHandle m_debounceTimer;

    /** @brief A display was connected: provisional rule for it, then restart the debounce. */
    void onOutputConnected(const std::string &connector);

    /** @brief The connected set changed: (re)start the debounce. */
    void restartDebounce();

    // Touchpad swipes between desktops (desktops.swipe).
    CSwipeTracker m_swipe;
    std::vector<CHyprSignalListener> m_swipeListeners;
    std::string m_swipeGroup; ///< group of the output the swipe started on

    // Application rules (vdm.app_rule) and windows launched by vdm.exec.
    // Scratchpads (v0.10)
    std::vector<SScratchpadSpec> m_scratchpads;
    std::map<std::string, SScratchpadRef> m_lastOpenScratchpads; ///< as last posted
    std::string m_scratchpadCause; ///< cause of the plugin's own change; empty: native
    uint64_t m_pendingScratchpadPost = 0;
    CHyprSignalListener m_specialListener;

    /** @brief The active desktop of the focused output's group, else of group main. */
    int currentDesktop() const;
    const SScratchpadSpec *scratchpadSpec(std::string_view name) const;
    /** @brief Fits a floating window that is bigger than @p connector, or out of it, inside it. */
    void keepOnOutput(const std::string &address, const std::string &connector);
    /** @brief A group left @p left: its scratchpads open on the group's outputs close. */
    void closeScratchpadsOnSwitch(const std::string &group, int left);
    /** @brief Destroying @p destroyed of @p count: scratchpad windows and open ones follow. */
    void renumberScratchpadsOnDestroy(int destroyed, int count);
    /** @brief Posts vdm.scratchpad for every scratchpad opened or closed since the last call. */
    void postScratchpadChanges();
    void onSpecialWorkspaceChanged();
    // Sticky windows (v0.11)
    std::set<std::string> m_sticky;
    uint64_t m_pendingStickyUpdate = 0;
    std::vector<std::string> m_stickyOpened; ///< matched by a sticky rule, made sticky later

    /**
     * @brief Makes a window sticky or not, posting vdm.sticky with @p cause. Made sticky, it
     *        goes to the desktop its output shows and a floating one is pinned; unsticked, it
     *        stays where it is, unpinned.
     */
    void setSticky(const std::string &address, bool on, std::string_view cause);
    /**
     * @brief A group switches from @p from to @p to: its sticky windows that the plugin moves
     *        go to the new workspaces first. @return The one to focus again after the switch.
     */
    std::optional<std::string> followStickyOnSwitch(const std::string &group, int from, int to);
    /** @brief Pins and unpins sticky windows as their floating and fullscreen state changed. */
    void scheduleStickyUpdate();
    void updateSticky();
    /** @brief A window closed: it is not sticky any more. */
    void forgetSticky(const std::string &address);
    /** @brief Unpins the sticky windows and forgets them (unload). */
    void clearSticky();

    /** @brief The scratchpad workspace a place goes to, when it is in a declared one. */
    std::optional<std::string> scratchpadOfPlace(const SPlace &place) const;

    std::vector<SAppRule> m_appRuleDecls;
    std::vector<SInstalledRule> m_appRules;
    bool m_appRulesStale = true; ///< Hyprland dropped its window rules (reload): install all
    struct SExecPlacement {
        CHyprlandUtils::WindowRuleHandle handle;
        std::string group; ///< switched to `desktop` when a window opens (follow), else empty
        int desktop = 0;
        std::chrono::steady_clock::time_point expires;
    };
    std::vector<SExecPlacement> m_execPlacements;
    uint64_t m_pendingRuleFollow = 0;
    std::string m_ruleFollowGroup;
    int m_ruleFollowDesktop = 0;
    CHyprSignalListener m_focusListener;
    CHyprSignalListener m_windowOpenListener;

    /** @brief Declaration name → connector of the outputs in the current selection. */
    std::vector<std::pair<std::string, std::string>> declaredConnectors() const;

    /**
     * @brief Resolves every application rule again and re-registers those whose workspace
     *        changed (all of them after a reload). Removes them all when @p remove.
     * @param focusedOutput the output with focus, when Hyprland has not recorded it yet.
     */
    void refreshAppRules(bool remove = false,
                         const std::optional<std::string> &focusedOutput = std::nullopt);

    /** @brief A window was mapped: groups follow rules and launches with follow. */
    void onWindowOpened(const std::string &address);

    /** @brief Switches the group of @p workspace's slot to its desktop (later, queued). */
    void followWorkspace(Scheme::WorkspaceId workspace);

    CHyprSignalListener m_layoutListener;
    CHyprlandUtils::TimerHandle m_overrideTimer;

    /** @brief Warns when outputs are not where the plugin's rules put them (kanshi…). */
    void checkOutputOverrides();

    /** @brief Monitor rules of a selection. */
    static std::vector<CHyprlandUtils::MonitorRuleSpec> rulesOf(const SSelection &selection);

    /** @brief Runs the queued commands, in order. */
    void flushQueue();

    /** @brief Coalesces resyncs requested from Hyprland handlers into one, run later. */
    void scheduleSync();

    /** @brief Creates (or adopts) a managed workspace, persistent and on @p connector. */
    void ensureWorkspace(Scheme::WorkspaceId id, const std::string &connector,
                         const std::string &name);

    /** @brief The properties the rule of @p id carries: its desktop's, or the defaults alone
     *         for a static slot's workspace. */
    SDesktopProperties propertiesOf(Scheme::WorkspaceId id) const;

    /** @brief The window @p address names (canonical form), or the focused one. */
    Result<CHyprlandUtils::WindowInfo>
    resolveWindow(const std::optional<std::string> &address) const;

    /** @brief Output rectangle of @p connector, logical pixels. */
    std::optional<SRect> outputRect(const std::string &connector) const;

    /**
     * @brief A slot (lane) that no longer exists: its windows join the same desktop on the
     *        first remaining slot of its group (else slot 0), and its workspaces lose their
     *        rules and persistence so that Hyprland destroys them once empty.
     */
    void retireLane(const SSlot &gone);

    // Lid (docs/design.md, Lid): device events, ACPI at load, manual override.
    std::shared_ptr<void> m_lidWatcher;
    std::optional<bool> m_lidDevice;          ///< nullopt: unknown, counts as open
    std::string m_lidDeviceSource = "acpi";   ///< where m_lidDevice came from
    std::optional<bool> m_lidOverride;        ///< vdctl lid closed|open
    bool m_lidReported = false;               ///< the state last acted upon

    /** @brief Whether an output is declared with lid = true. */
    bool hasLidOutput() const;

    /** @brief The state may have changed: report it and select again after the debounce. */
    void onLidChanged();

    /** @brief vdctl lid / vdm.lid: "closed", "open", or "auto" (back to the device). */
    Result<void> setLid(const std::string &state);

    // Arranging the displays by hand (docs/design.md, Capturing a layout).
    bool m_editingLayout = false;

    /**
     * @brief Ends the editing mode, if on, without applying anything: the caller selects.
     * @param cancelled the connected set or the lid changed: says so with a notice.
     */
    void endLayoutEditing(bool cancelled);

    /** @brief The vdm.profile event for the current selection and editing state. */
    void postProfileEvent();

    // Windows back on their display (docs/design.md, Docking).
    CHomeBook m_homes;
    /// Connector → display identity of the slots of the last sync: a slot that disappears
    /// may have lost its display already.
    std::map<std::string, std::string, std::less<>> m_identities;
    CHyprSignalListener m_windowMovedListener;
    CHyprSignalListener m_windowClosedListener;

    /**
     * @brief Windows whose display has a managed slot again go back to it, on the desktop
     *        they are on now (restore). Inside a sync, after the lanes are retired.
     */
    void restoreHomes();

    /** @brief Display identity of @p connector now (declaration, EDID with serial, connector). */
    std::string identityOf(const std::string &connector) const;

    /** @brief User rules on single managed workspaces already reported since the last reload. */
    std::set<std::string> m_reportedRuleConflicts;

    /**
     * @brief Warns about user rules on a single workspace in the reserved range: the plugin's
     *        rule takes precedence. Selector rules are not conflicts. Once per rule and reload.
     */
    void reportRuleConflicts();

    /**
     * @brief First sync: each group starts on the desktop of the managed workspace shown on
     *        its first slot, or 1. Later syncs keep the model's desktops.
     */
    void adoptActiveDesktops();

    // Sessions (docs/design.md, Sessions).
    std::filesystem::path m_sessionPath;
    bool m_sessionChecked = false;  ///< the file was looked at, with a valid configuration
    bool m_sessionWritable = false; ///< persist on, and no other running instance owns the file
    std::string m_sessionWritten;   ///< the content last written, saved_at left out
    int64_t m_sessionSavedAt = 0;   ///< when it was last written (ms), 0: not yet
    std::optional<std::string> m_sessionRestored; ///< "restart" or "reload" once restored
    CHyprlandUtils::TimerHandle m_sessionTimer;
    std::optional<SSession> m_loadedSession;          ///< read at load, until restored
    Session::eOwnership m_sessionOrigin = Session::eOwnership::Restart;
    CPlaceBook m_places; ///< places not taken yet (after a restart)
    struct SInstalledPlaceRule {
        SPlaceRule rule;
        std::string workspace; ///< the effect, "<id> silent"
        CHyprlandUtils::WindowRuleHandle handle;
    };
    std::vector<SInstalledPlaceRule> m_placeRules;
    struct SPlaceTaken {
        std::string address;
        SPlace place;
    };
    std::vector<SPlaceTaken> m_placesTaken; ///< windows mapped just now, placed on the next turn
    uint64_t m_pendingPlaceApply = 0;

    /**
     * @brief Native rules that open the next window of each pending key in its place. Rebuilt
     *        when a target changed, when @p rebuild (application rules re-registered after
     *        them would win), or after Hyprland dropped every rule (@p wiped); @p remove: gone.
     */
    void refreshPlaceRules(bool wiped, bool rebuild, bool remove = false);

    /** @brief A window was mapped: it takes its pending place, if one is waiting for it. */
    void takePlace(const std::string &address);

    /** @brief Puts the windows that took a place there: workspace, geometry, fullscreen. */
    void applyPlaces();

    /** @brief Managed slots with the identity of their display. */
    std::vector<SSlotIdentity> slotIdentities() const;

    /** @brief With the first valid configuration: reads the file and decides whether this
     *         instance may use it (persist off: nothing). */
    void checkSession();

    /** @brief Something the session holds may have changed: write in a second. */
    void scheduleSessionWrite();

    /** @brief What the session holds now. */
    SSession sessionSnapshot() const;

    /** @brief Groups whose desktop the session gives back, once the first sync adopted them. */
    std::vector<SSessionGroup> m_sessionGroups;

    /** @brief Before the first selection: the forced profile and the lid override. */
    void restoreSessionChoices();

    /** @brief First sync, before the workspaces are created: number of desktops, names. */
    void restoreSessionDesktops();

    /** @brief First sync, after adoption: groups, homes (plugin reload), pending places
     *         (restart); the notice and the vdm.session event. */
    void finishSessionRestore();

    /** @brief Switches the groups in m_groupsToShow to their active desktop. */
    void showGroups();

    /** @brief Groups to show again after their active desktop was removed by a reload. */
    std::vector<std::string> m_groupsToShow;

    /**
     * @brief count shrinks to @p newCount: the workspaces of the removed desktops lose their
     *        rules and persistence (windows stay), with a warning naming them.
     */
    void releaseRemovedDesktops(int newCount);
};

} // namespace VDM