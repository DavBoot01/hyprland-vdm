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

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief Name of the group every slot belongs to until profiles assign others. */
inline constexpr std::string_view MAIN_GROUP = "main";

/** @brief Target of a switch: a desktop number, or relative to the active one. */
struct SDesktopTarget {
    enum class eKind { Number, Next, Prev } kind = eKind::Number;
    int number = 0;

    static SDesktopTarget desktop(int n) { return {eKind::Number, n}; }
    static SDesktopTarget next() { return {eKind::Next, 0}; }
    static SDesktopTarget prev() { return {eKind::Prev, 0}; }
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

/**
 * @brief Natural order of connector names: "DP-2" < "DP-10" < "HDMI-A-1" < "eDP-1".
 *
 * Runs of digits compare by value, everything else byte by byte.
 */
bool naturalLess(std::string_view a, std::string_view b);

class CDesktopModel {
public:
    /** @brief Applies new settings; groups keep their active desktop if it still exists. */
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
    int count() const { return m_config.count; }

    /** @brief Display name of desktop @p desktop (1-based): runtime, configured or number. */
    std::string desktopName(int desktop) const;

    /**
     * @brief Renames a desktop until the next configure() (configuration reload).
     *
     * Errors: unknown desktop (not_found); empty name or a name another desktop uses
     * (bad_argument).
     */
    Result<void> rename(int desktop, std::string name);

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

    /** @brief Workspaces the slot keeps: desktops 1..count, or only 1 when static. */
    std::vector<Scheme::WorkspaceId> workspacesOf(const SSlot &slot) const;

    /** @brief The reserved range: slot lanes 0..max_slots-1 and every declared output lane. */
    std::vector<SLaneRange> reservedRanges() const;

    /** @brief Desktop and lane of @p workspace, or nullopt if outside the reserved range. */
    std::optional<SWorkspaceLocation> locate(Scheme::WorkspaceId workspace) const;

    /** @brief Names of the groups that have at least one slot, in slot order. */
    std::vector<std::string> groups() const;

    /** @brief Active desktop of @p group; 1 for a group never seen. */
    int activeDesktop(std::string_view group) const;

    /** @brief Sets the active desktop of @p group. Out-of-range values are ignored. */
    void setActiveDesktop(std::string_view group, int desktop);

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
     *        configuration says so, and stop at the ends otherwise.
     *
     * Errors: a desktop number outside 1..count (not_found).
     */
    Result<int> targetDesktop(std::string_view group, const SDesktopTarget &target) const;

    /** @brief Managed slots of @p group, in slot order. */
    std::vector<const SSlot *> slotsOfGroup(std::string_view group) const;

private:
    SDesktopsConfig m_config;
    std::vector<SSlot> m_slots;
    // Kept for groups without slots too: a group keeps its desktop while it has no output.
    std::map<std::string, int, std::less<>> m_active;
    std::map<int, std::string> m_runtimeNames; ///< vdm.rename; cleared by configure().
    std::vector<int> m_outputLanes;            ///< Lanes of output-bound declarations.
    std::vector<SSlotSpec> m_specs;            ///< Last setSlots(), re-applied by configure().
    bool m_fromProfile = false;
};

} // namespace VDM
