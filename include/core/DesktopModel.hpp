#pragma once

/**
 * @file DesktopModel.hpp
 * @brief Desktops, slots, groups and lanes: the pure state the plugin applies to Hyprland.
 *
 * No Hyprland headers: unit-tested on its own. The manager feeds it the connected outputs
 * and the configuration, and asks it which workspace goes where.
 */

#include "core/DesktopsConfig.hpp"
#include "core/Result.hpp"
#include "core/WorkspaceScheme.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief Name of the group every slot belongs to until profiles assign others. */
inline constexpr std::string_view MAIN_GROUP = "main";

/** @brief Target of a switch: a desktop number, or relative to the active one. */
struct SDesktopTarget {
    enum class eKind { Number, Next, Prev, Last } kind = eKind::Number;
    int number = 0;

    static SDesktopTarget desktop(int n) { return {eKind::Number, n}; }
    static SDesktopTarget next() { return {eKind::Next, 0}; }
    static SDesktopTarget prev() { return {eKind::Prev, 0}; }
    /** @brief The group's previous desktop (switch("last")). */
    static SDesktopTarget last() { return {eKind::Last, 0}; }
};

/** @brief An enabled output in slot order. */
struct SSlot {
    size_t index = 0;      ///< Position in slot order, from 0.
    std::string connector; ///< e.g. "DP-2".
    bool managed = false;  ///< false beyond max_slots: the plugin leaves it alone.
    int lane = 0;          ///< Block of workspace ids; meaningful when managed.
    std::string group;     ///< Empty for static or unmanaged slots.
    bool isStatic = false;
    eBinding binding = eBinding::Slot;
    std::string target; ///< {target} in workspace names: slot index, or declaration name

    bool operator==(const SSlot &) const = default;
};

/** @brief What the profile says about one slot (see setSlots). */
struct SSlotSpec {
    std::string connector;
    std::string group = "main";             ///< ignored when static
    bool isStatic = false;
    std::optional<std::string> declaration; ///< vdm.output name, if known
    std::optional<int> outputLane;          ///< set: binding = "output" with this lane
};

/** @brief Workspace ids owned by one lane: from..to inclusive. */
struct SLaneRange {
    int lane = 0;
    Scheme::WorkspaceId from = 0;
    Scheme::WorkspaceId to = 0;

    bool operator==(const SLaneRange &) const = default;
};

/** @brief Where a managed workspace belongs. */
struct SWorkspaceLocation {
    int desktop = 0;
    int lane = 0;

    bool operator==(const SWorkspaceLocation &) const = default;
};

/** @brief A workspace whose windows move to another one when a desktop is destroyed. */
struct SWorkspaceMove {
    Scheme::WorkspaceId from = 0;
    Scheme::WorkspaceId to = 0;

    bool operator==(const SWorkspaceMove &) const = default;
};

/** @brief What destroying a desktop does; computed before anything changes (see planDestroy). */
struct SDestroyPlan {
    int desktop = 0;                           ///< The desktop destroyed.
    std::vector<SWorkspaceMove> moves;         ///< In order: lane by lane, desktops increasing.
    std::vector<Scheme::WorkspaceId> released; ///< The last desktop's ids, empty afterwards.
    /** @brief Groups whose active desktop number changes: group, before, after. */
    struct SGroupChange {
        std::string group;
        int before = 0, after = 0;

        bool operator==(const SGroupChange &) const = default;
    };
    std::vector<SGroupChange> groups;
};

/** @brief What spare asks for: desktops to add, or to remove, at the end. */
struct SSpareDecision {
    int add = 0;
    int remove = 0;

    bool operator==(const SSpareDecision &) const = default;
};

/**
 * @brief Natural order of connector names: "DP-2" < "DP-10" < "HDMI-A-1" < "eDP-1".
 *
 * Runs of digits compare by value, everything else byte by byte.
 */
bool naturalLess(std::string_view a, std::string_view b);

class CDesktopModel {
public:
    /**
     * @brief Applies new settings. The number of desktops is kept, clamped to the new
     *        [min, max] (the first time: min); groups keep their active desktop if it still
     *        exists, otherwise they move to the last one; runtime names are dropped.
     */
    void configure(const SDesktopsConfig &config);

    /**
     * @brief Sets the enabled outputs. Without profiles the slot order is the natural order
     *        of the connector names and every managed slot is in group "main".
     */
    void setOutputs(std::vector<std::string> connectors);

    /**
     * @brief Sets the slots from a profile selection, in slot order. Slot-bound slots use
     *        lane = their index among slot-bound slots, and only the first max_slots are
     *        managed; output-bound slots use their declared lane and are always managed.
     */
    void setSlots(const std::vector<SSlotSpec> &slots);

    /** @brief Lanes of every output declared with binding = "output" (connected or not). */
    void setOutputLanes(std::vector<int> lanes) { m_outputLanes = std::move(lanes); }

    const SDesktopsConfig &config() const { return m_config; }
    /** @brief The desktops that exist now: 1..count(). */
    int count() const { return m_count; }
    int minCount() const { return m_config.minDesktops(); }
    int maxCount() const { return m_config.maxDesktops(); }

    /**
     * @brief Sets the number of desktops, clamped to [min, max]: desktops are added or
     *        removed at the end. Groups on a removed desktop move to the last one.
     */
    void setCount(int count);

    /**
     * @brief Number of desktops to start with at load: min, or the highest desktop up to max
     *        among @p inUse (workspaces with windows or shown on an output), whichever is more.
     */
    int startingCount(const std::vector<Scheme::WorkspaceId> &inUse) const;

    /**
     * @brief Checks that a desktop can be added and gives the name it would get: @p name,
     *        else the configured name of its position unless another desktop uses it, else
     *        its number.
     *
     * Errors: already max desktops (not_applicable); an empty name or one another desktop
     * uses (bad_argument).
     */
    Result<std::string> checkCreate(const std::optional<std::string> &name) const;

    /** @brief Adds desktop count() + 1, named as checkCreate says. Call checkCreate first. */
    void create(const std::optional<std::string> &name);

    /**
     * @brief What destroying @p desktop moves, releases and renumbers: the windows of the
     *        desktop go to the previous one (desktop 1: they stay, desktop 2 joins them), the
     *        following desktops move down by one, on every managed lane that is not static.
     *
     * Errors: already min desktops (not_applicable); no such desktop (not_found).
     */
    Result<SDestroyPlan> planDestroy(int desktop) const;

    /** @brief Applies a plan to the model: count, names shifted, active desktops. */
    void destroy(const SDestroyPlan &plan);

    /**
     * @brief Spare desktops (dynamic): keep dynamic.spare empty desktops at the end. Grows up
     *        to max; shrinks down to min, never removing a desktop that is shown or has
     *        windows. Without dynamic: nothing.
     * @param empty  empty[d - 1]: desktop d has no window (one entry per desktop).
     * @param shown  Desktops shown on an output (active desktops of the groups included).
     */
    SSpareDecision evaluateSpare(const std::vector<bool> &empty, const std::set<int> &shown) const;

    /** @brief Whether spare would add @p desktop again at once if it were destroyed. */
    bool spareWouldUndo(int desktop, const std::vector<bool> &empty) const;

    /** @brief Number of the desktop @p desktop becomes after destroying @p destroyed. */
    static int renumbered(int desktop, int destroyed) {
        return desktop < destroyed ? desktop : std::max(desktop - 1, 1);
    }

    /** @brief Display name of desktop @p desktop (1-based): runtime, configured or number. */
    std::string desktopName(int desktop) const;

    /**
     * @brief Renames a desktop until the next configure() (configuration reload).
     *
     * Errors: unknown desktop (not_found); empty name or a name another desktop uses
     * (bad_argument).
     */
    Result<void> rename(int desktop, std::string name);

    /** @brief Names given at runtime (rename, create, renumbering); "" names a desktop by its
     *         number. */
    const std::map<int, std::string> &runtimeNames() const { return m_runtimeNames; }

    /** @brief Runtime names from a session: desktops that exist; a name another desktop
     *         already shows is skipped. */
    void restoreRuntimeNames(const std::map<int, std::string> &names);

    /**
     * @brief The properties of @p desktop: runtime over configured over the defaults; the
     *        defaults alone for 0 (a static slot) or a desktop that does not exist.
     */
    SDesktopProperties properties(int desktop) const;

    /**
     * @brief Sets properties of @p desktop until the next configure(); the fields set in
     *        @p properties replace the runtime ones, the others stay.
     *
     * Errors: unknown desktop (not_found); a value validate() refuses (bad_argument).
     */
    Result<void> setProperties(int desktop, const SDesktopProperties &properties);

    /**
     * @brief Drops runtime properties of @p desktop: the fields named, or every one when
     *        @p fields is empty; what is configured applies again.
     *
     * Errors: unknown desktop (not_found); an unknown field (bad_argument).
     */
    Result<void> resetProperties(int desktop, const std::vector<std::string> &fields);

    /** @brief Properties given at runtime (set, renumbering), by desktop. */
    const std::map<int, SRuntimeProperties> &runtimeProperties() const {
        return m_runtimeProperties;
    }

    /** @brief Runtime properties from a session, for the desktops that exist. */
    void restoreRuntimeProperties(const std::map<int, SRuntimeProperties> &properties);

    /** @brief The desktop a slot shows (nullopt for a static slot) and its wallpaper. */
    struct SSlotWallpaper {
        std::optional<int> desktop;
        std::optional<std::string> wallpaper;

        bool operator==(const SSlotWallpaper &) const = default;
    };
    SSlotWallpaper wallpaperOf(const SSlot &slot) const;

    /** @brief The previous desktop of @p group from a session (nullopt: none). Ignored when
     *         it does not exist or is the active one. */
    void setPreviousDesktop(std::string_view group, std::optional<int> desktop);

    const std::vector<SSlot> &slots() const { return m_slots; }

    /** @brief Managed slots only, in slot order. */
    std::vector<const SSlot *> managedSlots() const;

    /** @brief Managed slot using @p lane, or nullptr. */
    const SSlot *slotForLane(int lane) const;

    /** @brief Slot shown on @p connector, or nullptr. */
    const SSlot *slotForConnector(std::string_view connector) const;

    /** @brief Workspace id of @p desktop on @p slot (the first one for static slots). */
    Scheme::WorkspaceId workspaceId(int desktop, const SSlot &slot) const;

    /** @brief Workspace name from name_template: {name}, {index} and {target} replaced. */
    std::string workspaceName(int desktop, const SSlot &slot) const;

    /** @brief Workspaces the slot keeps: desktops 1..count(), or only 1 when static. */
    std::vector<Scheme::WorkspaceId> workspacesOf(const SSlot &slot) const;

    /**
     * @brief The reserved range: slot lanes 0..max_slots-1 and every declared output lane,
     *        desktops 1..max (ids the plugin may use).
     */
    std::vector<SLaneRange> reservedRanges() const;

    /** @brief Desktop and lane of a managed @p workspace (desktops 1..count()), or nullopt. */
    std::optional<SWorkspaceLocation> locate(Scheme::WorkspaceId workspace) const;

    /** @brief Desktop and lane of @p workspace in the reserved range (up to max), or nullopt. */
    std::optional<SWorkspaceLocation> locateReserved(Scheme::WorkspaceId workspace) const;

    /** @brief Names of the groups that have at least one slot, in slot order. */
    std::vector<std::string> groups() const;

    /** @brief Active desktop of @p group; 1 for a group never seen. */
    int activeDesktop(std::string_view group) const;

    /**
     * @brief Sets the active desktop of @p group. Out-of-range values are ignored. A change
     *        makes the desktop shown before the group's previous desktop.
     */
    void setActiveDesktop(std::string_view group, int desktop);

    /** @brief The desktop @p group showed before its last change, if any. */
    std::optional<int> previousDesktop(std::string_view group) const;

    /**
     * @brief Group a switch applies to: @p group if given; otherwise the group of @p output;
     *        otherwise the group of the focused output; otherwise "main".
     *
     * Errors: unknown group or output (not_found); an output that is static or unmanaged
     * (not_applicable).
     */
    Result<std::string> targetGroup(const std::optional<std::string> &group,
                                    const std::optional<std::string> &output,
                                    const std::optional<std::string> &focusedOutput) const;

    /**
     * @brief Desktop a switch of @p group goes to. next/prev wrap around when the
     *        configuration says so, and stop at the ends otherwise; last is the previous
     *        desktop, or the active one when there is none.
     * @param backAndForth a number equal to the active desktop goes to the previous one when
     *        desktops.back_and_forth is on (explicit switches only, not follows).
     *
     * Errors: a desktop number outside 1..count() (not_found).
     */
    Result<int> targetDesktop(std::string_view group, const SDesktopTarget &target,
                              bool backAndForth = false) const;

    /** @brief Managed slots of @p group, in slot order. */
    std::vector<const SSlot *> slotsOfGroup(std::string_view group) const;

private:
    SDesktopsConfig m_config;
    int m_count = 0; ///< Desktops that exist now; 0 before the first configure().
    std::vector<SSlot> m_slots;
    // Kept for groups without slots too: a group keeps its desktop while it has no output.
    std::map<std::string, int, std::less<>> m_active;
    /// Previous desktop of each group (switch("last")); never equal to the active one.
    std::map<std::string, int, std::less<>> m_previous;
    /// vdm.rename and renumbering; "" names a desktop by its number. Cleared by configure().
    std::map<int, std::string> m_runtimeNames;
    /// Properties set at runtime and moved by renumbering. Cleared by configure().
    std::map<int, SRuntimeProperties> m_runtimeProperties;
    std::vector<int> m_outputLanes; ///< Lanes of output-bound declarations.
    std::vector<SSlotSpec> m_specs; ///< Last setSlots(), re-applied by configure().
    bool m_fromProfile = false;
};

} // namespace VDM
