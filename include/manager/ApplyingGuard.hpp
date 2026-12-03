#pragma once

/**
 * @file ApplyingGuard.hpp
 * @brief Marks the plugin as changing workspaces and windows itself, so that its own listeners
 *        ignore the events it causes.
 */

namespace VDM {

/** @brief Sets a flag for the guard's lifetime, then gives it back its previous value. */
class CApplyingGuard {
public:
    explicit CApplyingGuard(bool &flag)
        : m_flag(flag),
          m_previous(flag) {
        m_flag = true;
    }
    ~CApplyingGuard() { m_flag = m_previous; }
    CApplyingGuard(const CApplyingGuard &) = delete;
    CApplyingGuard &operator=(const CApplyingGuard &) = delete;

private:
    bool &m_flag;
    bool m_previous;
};

} // namespace VDM
