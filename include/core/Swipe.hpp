#pragma once

/**
 * @file Swipe.hpp
 * @brief Decides what to do with touchpad swipes: switch desktops or leave them to
 *        Hyprland. Pure state machine, unit-tested.
 *
 * Hyprland reports the number of fingers when a swipe begins but its direction only with the
 * updates. A candidate swipe is therefore held back (its events cancelled) until the movement
 * shows a direction: horizontal swipes stay with the plugin, vertical ones are given back to
 * Hyprland by replaying the held events.
 */

#include "core/DesktopsConfig.hpp"

#include <optional>
#include <vector>

namespace VDM {

class CSwipeTracker {
public:
    /** @brief Movement (in touchpad units) after which the direction is decided. */
    static constexpr double DECIDE_AFTER = 20;

    struct SDelta {
        double dx = 0, dy = 0;
    };

    /** @brief Answer to an update. */
    struct SUpdate {
        bool cancel = false;   ///< cancel this event
        bool giveBack = false; ///< replay the held begin and updates to Hyprland, then pass
    };

    /** @brief Answer to the end of a swipe. */
    struct SEnd {
        bool cancel = false;
        std::optional<int> step; ///< +1 next desktop, -1 previous
    };

    void configure(std::optional<SSwipeConfig> config) { m_config = config; }

    /**
     * @brief A swipe begins with @p fingers. @p eligible: it starts on an output with a
     *        non-static managed slot.
     * @return true to cancel the event (the plugin holds the swipe).
     */
    bool begin(unsigned fingers, bool eligible);

    SUpdate update(double dx, double dy);

    SEnd end(bool cancelled);

    /** @brief Fingers of the held swipe, for the replay. */
    unsigned fingers() const { return m_fingers; }

    /** @brief Updates held while undecided, for the replay. */
    const std::vector<SDelta> &held() const { return m_held; }

private:
    enum class eState { Idle, PassThrough, Undecided, Horizontal };

    std::optional<SSwipeConfig> m_config;
    eState m_state = eState::Idle;
    unsigned m_fingers = 0;
    double m_dx = 0, m_dy = 0;
    std::vector<SDelta> m_held;
};

} // namespace VDM
