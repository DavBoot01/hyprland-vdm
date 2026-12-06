/**
 * @file Sticky.cpp
 * @brief The manager's sticky windows: windows on every desktop of their output
 *        (docs/design.md, Sticky windows). The decisions are in core/Sticky.
 */

#include "ipc/Events.hpp"
#include "log/LoggerFacade.hpp"
#include "manager/ApplyingGuard.hpp"
#include "manager/VirtualDesktopManager.hpp"

#include <format>

namespace VDM {

Result<void> CVirtualDesktopManager::stickyAction(const SStickyCommand &command) {
    if (!m_hypr || !isReady())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    const auto window = resolveWindow(command.window);
    if (!window)
        return std::unexpected(window.error());
    const bool on = applyStickyAction(command.action, m_sticky.contains(window->address));
    if (on && window->special)
        return fail(
            eErrorCode::NotApplicable,
            std::format("{} is on a special workspace: it cannot be sticky", window->address));
    setSticky(window->address, on, "toggle");
    return {};
}

void CVirtualDesktopManager::setSticky(const std::string &address, bool on,
                                       std::string_view cause) {
    const auto window = m_hypr->getWindow(address);
    // A window on a special workspace (a scratchpad) has no desktop to follow.
    if (!window || on == m_sticky.contains(address) || (on && window->special))
        return;
    CApplyingGuard applying(m_applying);
    if (on) {
        m_sticky.insert(address);
        // Made sticky on a desktop its output does not show (a session restored on another
        // desktop): it goes to the shown one.
        const auto location = window->special ? std::nullopt : m_model.locate(window->workspace);
        const auto *slot = location ? m_model.slotForLane(location->lane) : nullptr;
        if (slot && slot->managed && !slot->isStatic) {
            const auto shown = m_model.workspaceId(m_model.activeDesktop(slot->group), *slot);
            if (shown != window->workspace && !m_hypr->moveWindowToWorkspace(address, shown))
                AppLog::logWarn(std::format("sticky: cannot move {} to {}", address, shown));
        }
        if (stickyHow(window->floating, window->fullscreen != 0) == eStickyHow::Pin &&
            !window->pinned && !m_hypr->setWindowPinned(address, true))
            AppLog::logWarn(std::format("sticky: cannot pin {}", address));
    } else {
        m_sticky.erase(address);
        if (window->pinned && !m_hypr->setWindowPinned(address, false))
            AppLog::logWarn(std::format("sticky: cannot unpin {}", address));
    }
    // A floating change still settling (floated right before) is caught on the next turn.
    if (on)
        scheduleStickyUpdate();
    AppLog::logInfo(std::format("sticky: {} {} ({})", address, on ? "on" : "off", cause));
    Events::post(
        "sticky",
        {{"address", address}, {"sticky", on}, {"connector", window->monitor}, {"cause", cause}});
    scheduleSessionWrite();
}

std::optional<std::string> CVirtualDesktopManager::followStickyOnSwitch(const std::string &group,
                                                                        int from, int to) {
    if (m_sticky.empty())
        return std::nullopt;
    std::vector<SStickyWindow> windows;
    for (const auto &address : m_sticky)
        if (const auto window = m_hypr->getWindow(address))
            windows.push_back({address,
                               window->special ? std::nullopt : std::optional(window->workspace),
                               // Hyprland moves pinned windows itself; the plugin moves the others.
                               window->pinned ? eStickyHow::Pin : eStickyHow::Move});
    const auto focused = m_hypr->getFocusedWindow();
    std::optional<std::string> refocus;
    for (const auto &move : stickyMoves(windows, switchChanges(m_model, group, from, to))) {
        if (!m_hypr->moveWindowToWorkspace(move.address, move.to)) {
            AppLog::logWarn(std::format("sticky: cannot move {} to {}", move.address, move.to));
            continue;
        }
        if (focused && focused->address == move.address)
            refocus = move.address;
    }
    return refocus;
}

void CVirtualDesktopManager::scheduleStickyUpdate() {
    if (m_pendingStickyUpdate != 0 || (m_sticky.empty() && m_stickyOpened.empty()))
        return;
    // Inside Hyprland's handlers: pin and unpin on the next turn.
    m_pendingStickyUpdate = m_hypr->doLater([this] {
        m_pendingStickyUpdate = 0;
        updateSticky();
    });
}

void CVirtualDesktopManager::updateSticky() {
    for (const auto &address : std::exchange(m_stickyOpened, {}))
        setSticky(address, true, "rule");
    CApplyingGuard applying(m_applying);
    for (const auto &address : std::set(m_sticky)) {
        const auto window = m_hypr->getWindow(address);
        if (!window) {
            forgetSticky(address);
            continue;
        }
        // Moved into a special workspace (a scratchpad): not sticky any more.
        if (window->special) {
            setSticky(address, false, "scratchpad");
            continue;
        }
        // Made floating: pinned; made tiled or fullscreen: Hyprland unpins it (or the plugin
        // does) and the plugin moves it from then on.
        const bool pin = stickyHow(window->floating, window->fullscreen != 0) == eStickyHow::Pin;
        if (pin != window->pinned && !m_hypr->setWindowPinned(address, pin))
            AppLog::logWarn(std::format("sticky: cannot {} {}", pin ? "pin" : "unpin", address));
    }
}

void CVirtualDesktopManager::forgetSticky(const std::string &address) {
    if (!m_sticky.erase(address))
        return;
    AppLog::logInfo(std::format("sticky: {} closed", address));
    Events::post(
        "sticky",
        {{"address", address}, {"sticky", false}, {"connector", nullptr}, {"cause", "closed"}});
}

void CVirtualDesktopManager::clearSticky() {
    if (m_hypr) {
        m_hypr->cancelDoLater(m_pendingStickyUpdate);
        for (const auto &address : m_sticky)
            if (const auto window = m_hypr->getWindow(address); window && window->pinned)
                (void)m_hypr->setWindowPinned(address, false);
    }
    m_pendingStickyUpdate = 0;
    m_sticky.clear();
    m_stickyOpened.clear();
}

} // namespace VDM
