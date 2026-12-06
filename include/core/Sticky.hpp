#pragma once

/**
 * @file Sticky.hpp
 * @brief Sticky windows: windows on every desktop of their output (docs/design.md, Sticky
 *        windows). Pure, unit-tested.
 *
 * A floating sticky window is pinned with Hyprland's pin, which moves it with its output's
 * workspace; any other sticky window (tiled, fullscreen) is moved by the plugin. What is
 * decided here is which of the two a window needs, what an action does to the sticky state
 * and which windows a change of workspaces moves where.
 */

#include "core/DesktopModel.hpp"
#include "core/WorkspaceScheme.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief Tag a sticky rule gives the windows it matches, for the user's own rules. */
inline constexpr std::string_view STICKY_TAG = "vdm-sticky";

/** @brief How a sticky window follows its output. */
enum class eStickyHow {
    Pin,  ///< Floating, not fullscreen: Hyprland's pin.
    Move, ///< Tiled or fullscreen: moved by the plugin.
};

/** @brief How a sticky window follows its output, from its floating and fullscreen state. */
eStickyHow stickyHow(bool floating, bool fullscreen);

/**
 * @brief Whether a window is sticky after @p action ("on", "off" or "toggle"), from whether
 *        it is now.
 */
bool applyStickyAction(std::string_view action, bool sticky);

/** @brief A sticky window, where it is and how it follows. */
struct SStickyWindow {
    std::string address;
    std::optional<Scheme::WorkspaceId> workspace; ///< nullopt: on a special workspace.
    eStickyHow how = eStickyHow::Move;

    bool operator==(const SStickyWindow &) const = default;
};

/** @brief A sticky window the plugin moves to another workspace. */
struct SStickyMove {
    std::string address;
    Scheme::WorkspaceId to = 0;

    bool operator==(const SStickyMove &) const = default;
};

/**
 * @brief The workspaces a switch of @p group from desktop @p from to @p to replaces, old →
 *        new, one per managed slot of the group (static slots have no desktops).
 */
std::map<Scheme::WorkspaceId, Scheme::WorkspaceId>
switchChanges(const CDesktopModel &model, std::string_view group, int from, int to);

/**
 * @brief The change a native workspace change on one output is for sticky windows: @p shown
 *        replaced @p left, both desktops of the plugin on the same lane. nullopt otherwise
 *        (a workspace outside the desktops is not followed, nor are other lanes).
 */
std::optional<std::pair<Scheme::WorkspaceId, Scheme::WorkspaceId>>
nativeChange(const CDesktopModel &model, Scheme::WorkspaceId left, Scheme::WorkspaceId shown);

/**
 * @brief The sticky windows the plugin moves for @p changes (old workspace → new): those it
 *        moves itself (eStickyHow::Move) on an old workspace. Pinned windows follow by
 *        themselves.
 */
std::vector<SStickyMove>
stickyMoves(const std::vector<SStickyWindow> &windows,
            const std::map<Scheme::WorkspaceId, Scheme::WorkspaceId> &changes);

} // namespace VDM
