#pragma once

/**
 * @file Homes.hpp
 * @brief Where windows go back when their display returns (docs/design.md, Docking). Pure.
 *
 * When a slot disappears the plugin merges its windows into another slot; with restore on,
 * each of them remembers the display it came from (its home) and goes back to it when that
 * display gets a slot again. The book only holds the homes; the manager records them, tells
 * it where windows go, and carries out the restore plan.
 */

#include "core/DesktopModel.hpp"
#include "core/Geometry.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief The display a window goes back to, and how it was there. */
struct SHome {
    std::string identity;          ///< The display (see displayIdentity).
    int lane = 0;                  ///< Lane the window was merged into; leaving it drops the home.
    std::optional<SRect> floating; ///< Floating windows: position relative to the output, size.
    int fullscreen = 0;            ///< 0 none, 1 maximized, 2 fullscreen.

    bool operator==(const SHome &) const = default;
};

/** @brief Homes of the windows the plugin merged away from their display. */
class CHomeBook {
public:
    /**
     * @brief A window was merged into @p home.lane. A window that already has a home (a
     *        second display unplugged afterwards) keeps it: only the lane changes.
     */
    void record(const std::string &address, SHome home);

    /** @brief The home of @p address, or nullptr. */
    const SHome *find(std::string_view address) const;

    /** @brief The window closed, or went back: its home is dropped. */
    void forget(std::string_view address);

    /**
     * @brief The window is now on @p lane (nullopt: an unmanaged, special or named workspace).
     *        Its home is dropped unless that is the lane it was merged into: other desktops of
     *        the same display keep it.
     */
    void moved(std::string_view address, std::optional<int> lane);

    /** @brief Every window with a home, by address. */
    const std::map<std::string, SHome, std::less<>> &entries() const { return m_homes; }

    bool empty() const { return m_homes.empty(); }
    void clear() { m_homes.clear(); }

private:
    std::map<std::string, SHome, std::less<>> m_homes;
};

/** @brief A managed slot and the display it is on. */
struct SSlotIdentity {
    const SSlot *slot = nullptr;
    std::string identity;
};

/** @brief A window going back to its display. */
struct SRestoreMove {
    std::string address;
    Scheme::WorkspaceId workspace = 0; ///< On the home slot, the desktop the window is on now.
    std::string connector;             ///< The home slot's output.
    SHome home;

    bool operator==(const SRestoreMove &) const = default;
};

/** @brief What a restore does: windows that move, and homes dropped without a move. */
struct SRestorePlan {
    std::vector<SRestoreMove> moves;
    /** @brief Already on their display (it took the lane they were merged into), or on a
     *         workspace the plugin no longer manages. */
    std::vector<std::string> dropped;
};

/**
 * @brief For every window whose home is the display of one of @p slots: the workspace of
 *        that slot for the desktop the window is on now (a static slot: its only workspace).
 *
 * @param windows Every window with a home and the workspace it is on now; windows not in
 *        the book are ignored, and homes of windows not listed are left alone.
 */
SRestorePlan planRestore(const CHomeBook &book, const CDesktopModel &model,
                         const std::vector<SSlotIdentity> &slots,
                         const std::vector<std::pair<std::string, Scheme::WorkspaceId>> &windows);

} // namespace VDM
