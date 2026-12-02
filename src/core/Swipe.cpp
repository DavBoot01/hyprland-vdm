#include "core/Swipe.hpp"

#include <cmath>
#include <utility>

namespace VDM {

bool CSwipeTracker::begin(unsigned fingers, bool eligible) {
    m_dx = m_dy = 0;
    m_held.clear();
    m_fingers = fingers;
    if (!m_config || !eligible || fingers != static_cast<unsigned>(m_config->fingers)) {
        m_state = eState::PassThrough;
        return false;
    }
    m_state = eState::Undecided;
    return true;
}

CSwipeTracker::SUpdate CSwipeTracker::update(double dx, double dy) {
    switch (m_state) {
    case eState::Idle:
    case eState::PassThrough:
        return {};
    case eState::Horizontal:
        m_dx += dx, m_dy += dy;
        return {.cancel = true};
    case eState::Undecided:
        break;
    }
    m_dx += dx, m_dy += dy;
    m_held.push_back({dx, dy});
    if (std::abs(m_dx) + std::abs(m_dy) < DECIDE_AFTER)
        return {.cancel = true};
    if (std::abs(m_dx) >= std::abs(m_dy)) {
        m_state = eState::Horizontal;
        return {.cancel = true};
    }
    // Vertical: Hyprland gets the swipe back, held events first, this one included.
    m_state = eState::PassThrough;
    return {.cancel = true, .giveBack = true};
}

CSwipeTracker::SEnd CSwipeTracker::end(bool cancelled) {
    const auto state = std::exchange(m_state, eState::Idle);
    switch (state) {
    case eState::Idle:
    case eState::PassThrough:
        return {};
    case eState::Undecided:
        return {.cancel = true}; // too short to tell: nothing happens
    case eState::Horizontal:
        break;
    }
    if (cancelled || std::abs(m_dx) < m_config->distance)
        return {.cancel = true};
    // Fingers moving left show what is on the right: the next desktop.
    int step = m_dx < 0 ? +1 : -1;
    if (m_config->invert)
        step = -step;
    return {.cancel = true, .step = step};
}

} // namespace VDM
