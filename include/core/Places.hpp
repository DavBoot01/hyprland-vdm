#pragma once

/**
 * @file Places.hpp
 * @brief Windows reopened in their place after a restart (docs/design.md, Sessions). Pure.
 *
 * The places of the previous session wait until a window opens that takes one: same class and
 * initial title, else same class. Each is taken once. The manager installs a native window rule
 * per key so that the window appears in its place, and moves a window that did not.
 */

#include "core/DesktopModel.hpp"
#include "core/Homes.hpp"
#include "core/Session.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief A native rule for pending places: a class, and an initial title or any title. */
struct SPlaceRule {
    std::string appClass;
    std::optional<std::string> initialTitle; ///< nullopt: any window of the class.
    SPlace place;                            ///< The place a matching window takes now.

    bool operator==(const SPlaceRule &) const = default;
};

/** @brief Places waiting for a window, in the order they were saved. */
class CPlaceBook {
public:
    CPlaceBook() = default;
    explicit CPlaceBook(std::vector<SPlace> pending) : m_pending(std::move(pending)) {}

    /**
     * @brief The place a window opening with @p appClass and @p initialTitle takes: the first
     *        with the same class and initial title, else the first with the same class. It is
     *        no longer pending.
     */
    std::optional<SPlace> take(std::string_view appClass, std::string_view initialTitle);

    /**
     * @brief The rules that put the next window of each key in its place: one per class (the
     *        class's first place), then one per class and initial title (that pair's first
     *        place). Hyprland applies the last matching rule, so title rules come after.
     */
    std::vector<SPlaceRule> rules() const;

    const std::vector<SPlace> &pending() const { return m_pending; }
    bool empty() const { return m_pending.empty(); }
    void clear() { m_pending.clear(); }

private:
    std::vector<SPlace> m_pending;
};

/** @brief Where a place puts its window now. */
struct SPlaceTarget {
    Scheme::WorkspaceId workspace = 0;
    std::string connector;
    int lane = 0;
    bool away = false; ///< Its display has no slot: on group main's first slot, with a home.

    bool operator==(const SPlaceTarget &) const = default;
};

/**
 * @brief The workspace of @p place now: its desktop on the slot of its display (a static slot:
 *        its only workspace); without that slot, the same desktop on the first slot of group
 *        "main" (else the first managed slot), marked away. A desktop beyond the current number
 *        is the last one. nullopt without any managed slot.
 */
std::optional<SPlaceTarget> resolvePlace(const SPlace &place, const CDesktopModel &model,
                                         const std::vector<SSlotIdentity> &slots);

/** @brief @p text as a regular expression that matches exactly it. */
std::string exactRegex(std::string_view text);

} // namespace VDM
