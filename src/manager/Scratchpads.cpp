/**
 * @file Scratchpads.cpp
 * @brief The manager's scratchpads: every desktop's special workspaces special:vdm-<n>-<name>
 *        (docs/design.md, Scratchpads). The decisions are in core/Scratchpads.
 */

#include "manager/VirtualDesktopManager.hpp"

#include "ipc/Events.hpp"
#include "log/LoggerFacade.hpp"
#include "manager/ApplyingGuard.hpp"

#include <algorithm>
#include <format>

namespace VDM {

std::map<std::string, SScratchpadRef> CVirtualDesktopManager::openScratchpads() const {
    std::map<std::string, SScratchpadRef> open;
    if (!m_hypr)
        return open;
    for (const auto &[connector, name] : m_hypr->getOpenSpecialWorkspaces())
        if (auto ref = parseScratchpadWorkspace(name))
            open.emplace(connector, std::move(*ref));
    return open;
}

std::map<SScratchpadRef, std::vector<std::string>>
CVirtualDesktopManager::scratchpadWindows() const {
    std::map<SScratchpadRef, std::vector<std::string>> windows;
    if (!m_hypr)
        return windows;
    for (const auto &address : m_hypr->getMappedWindows()) {
        const auto info = m_hypr->getWindow(address);
        if (!info || !info->special)
            continue;
        if (auto ref = parseScratchpadWorkspace(info->workspaceName))
            windows[*ref].push_back(info->address);
    }
    return windows;
}

int CVirtualDesktopManager::currentDesktop() const {
    // The focused output's group; a static output has no desktop: group main's.
    const auto group =
        m_model.targetGroup(std::nullopt, std::nullopt, m_hypr->getFocusedMonitorName());
    return m_model.activeDesktop(group ? *group : std::string(MAIN_GROUP));
}

const SScratchpadSpec *CVirtualDesktopManager::scratchpadSpec(std::string_view name) const {
    const auto it = std::ranges::find(m_scratchpads, name, &SScratchpadSpec::name);
    return it == m_scratchpads.end() ? nullptr : &*it;
}

Result<void> CVirtualDesktopManager::scratchpadAction(const SScratchpadCommand &command) {
    if (!m_hypr || !m_configApplied || m_model.slots().empty())
        return fail(eErrorCode::NotReady, "the plugin has not set up its desktops yet");
    const auto *spec = scratchpadSpec(command.name);
    if (!spec)
        return fail(eErrorCode::NotFound,
                    std::format("no scratchpad '{}' (declare it with vdm.scratchpad)", command.name));
    const SScratchpadRef ref{currentDesktop(), spec->name};
    const auto workspace = scratchpadWorkspace(ref);

    if (command.action == "move") {
        const auto window = resolveWindow(command.window);
        if (!window)
            return std::unexpected(window.error());
        const auto focused = m_hypr->getFocusedMonitorName();
        if (window->workspaceName != workspace) {
            // Into a scratchpad: it has no desktop to follow any more.
            setSticky(window->address, false, "scratchpad");
            if (!m_hypr->moveWindowToNamedWorkspace(window->address, workspace))
                return fail(eErrorCode::Internal,
                            std::format("cannot move {} to {}", window->address, workspace));
            AppLog::logInfo(std::format("scratchpad: {} into {}", window->address, workspace));
            // Shown at once where the user is, with the window focused: a window that just
            // vanished into a closed scratchpad looks lost.
            if (focused) {
                const auto cause = std::exchange(m_scratchpadCause, "move");
                (void)m_hypr->showSpecialWorkspace(workspace, *focused);
                postScratchpadChanges();
                m_scratchpadCause = cause;
                keepOnOutput(window->address, *focused);
            }
            (void)m_hypr->focusWindow(window->address);
            scheduleSessionWrite();
            return {};
        }
        // Already there: back to the current desktop, on the focused output.
        const auto *slot = focused ? m_model.slotForConnector(*focused) : nullptr;
        if (!slot || !slot->managed) {
            const auto main = m_model.slotsOfGroup(MAIN_GROUP);
            slot = main.empty() ? nullptr : main.front();
        }
        if (!slot)
            return fail(eErrorCode::NotApplicable, "no output to take the window to");
        const int desktop = slot->isStatic ? 1 : ref.desktop;
        const auto id = m_model.workspaceId(desktop, *slot);
        ensureWorkspace(id, slot->connector, m_model.workspaceName(desktop, *slot));
        if (!m_hypr->moveWindowToWorkspace(window->address, id))
            return fail(eErrorCode::Internal,
                        std::format("cannot move {} to workspace {}", window->address, id));
        AppLog::logInfo(std::format("scratchpad: {} out of {} to workspace {}", window->address,
                                    workspace, id));
        // Left empty, the scratchpad would stay open over the desktop with nothing to focus.
        if (!scratchpadWindows().contains(ref)) {
            const auto cause = std::exchange(m_scratchpadCause, "move");
            for (const auto &[connector, r] : openScratchpads())
                if (r == ref)
                    (void)m_hypr->hideSpecialWorkspace(connector);
            postScratchpadChanges();
            m_scratchpadCause = cause;
        }
        keepOnOutput(window->address, slot->connector);
        (void)m_hypr->focusWindow(window->address);
        scheduleSessionWrite();
        return {};
    }

    const auto open = openScratchpads();
    std::optional<std::string> openOn;
    for (const auto &[connector, r] : open)
        if (r == ref)
            openOn = connector;
    const auto windows = scratchpadWindows();
    const bool hasWindows = windows.contains(ref);
    const auto focused = m_hypr->getFocusedMonitorName().value_or("");
    const auto plan = planToggle(openOn, focused, hasWindows, spec->exec.has_value());
    if (plan == eScratchpadToggle::OpenAndExec) {
        if (!m_hypr->spawnPlaced(*spec->exec, std::format("{} silent", workspace)))
            return fail(eErrorCode::Internal,
                        std::format("scratchpad {}: cannot run '{}'", spec->name, *spec->exec));
        AppLog::logInfo(std::format("scratchpad: {} runs '{}'", workspace, *spec->exec));
    }
    {
        const auto cause = std::exchange(m_scratchpadCause, "toggle");
        const bool done = m_hypr->toggleSpecialWorkspace(workspace);
        postScratchpadChanges();
        m_scratchpadCause = cause;
        if (!done)
            return fail(eErrorCode::Internal, std::format("cannot toggle {}", workspace));
    }
    if (plan == eScratchpadToggle::Open || plan == eScratchpadToggle::MoveHere)
        if (const auto it = windows.find(ref); it != windows.end() && !focused.empty())
            for (const auto &address : it->second)
                keepOnOutput(address, focused);
    return {};
}

void CVirtualDesktopManager::keepOnOutput(const std::string &address,
                                         const std::string &connector) {
    // A floating window bigger than the output, or outside it, would cover it or be out of
    // reach: fit it in the output's usable area, centred.
    const auto window = m_hypr->getWindow(address);
    const auto output = m_hypr->getMonitorInfo(connector);
    if (!window || !output || !window->floating || window->fullscreen != 0)
        return;
    const double left = output->x + output->reservedLeft, top = output->y + output->reservedTop;
    const double width = output->width - output->reservedLeft - output->reservedRight;
    const double height = output->height - output->reservedTop - output->reservedBottom;
    if (width <= 0 || height <= 0)
        return;
    if (window->x >= left && window->y >= top && window->x + window->w <= left + width &&
        window->y + window->h <= top + height)
        return;
    const double w = std::min(window->w, width), h = std::min(window->h, height);
    (void)m_hypr->setWindowGeometry(address, left + (width - w) / 2, top + (height - h) / 2, w, h);
    AppLog::logInfo(std::format("scratchpad: {} fitted in {}", address, connector));
}

void CVirtualDesktopManager::closeScratchpadsOnSwitch(const std::string &group, int left) {
    if (!m_hypr)
        return;
    std::set<std::string> connectors;
    for (const auto *slot : m_model.slotsOfGroup(group))
        connectors.insert(slot->connector);
    const auto closed = closedBySwitch(openScratchpads(), connectors, left);
    if (closed.empty())
        return;
    const auto cause = std::exchange(m_scratchpadCause, "switch");
    for (const auto &connector : closed)
        (void)m_hypr->hideSpecialWorkspace(connector);
    postScratchpadChanges();
    m_scratchpadCause = cause;
}

void CVirtualDesktopManager::renumberScratchpadsOnDestroy(int destroyed, int count) {
    const auto windows = scratchpadWindows();
    const auto openBefore = openScratchpads();
    std::set<SScratchpadRef> withWindows;
    for (const auto &[ref, _] : windows)
        withWindows.insert(ref);
    const auto cause = std::exchange(m_scratchpadCause, "destroy");
    for (const auto &move : renumberScratchpads(withWindows, destroyed, count)) {
        const auto to = scratchpadWorkspace(move.to);
        for (const auto &address : windows.at(move.from))
            if (!m_hypr->moveWindowToNamedWorkspace(address, to))
                AppLog::logWarn(std::format("destroy: cannot move {} from {} to {}", address,
                                            scratchpadWorkspace(move.from), to));
    }
    const auto openAfter = renumberOpenScratchpads(openBefore, destroyed);
    for (const auto &[connector, ref] : openBefore) {
        const auto it = openAfter.find(connector);
        if (it == openAfter.end())
            (void)m_hypr->hideSpecialWorkspace(connector);
        else if (it->second != ref)
            (void)m_hypr->showSpecialWorkspace(scratchpadWorkspace(it->second), connector);
    }
    postScratchpadChanges();
    m_scratchpadCause = cause;
}

void CVirtualDesktopManager::postScratchpadChanges() {
    const auto now = openScratchpads();
    const auto cause = m_scratchpadCause.empty() ? std::string("native") : m_scratchpadCause;
    const auto post = [&](const std::string &connector, const SScratchpadRef &ref, bool open) {
        Events::post("scratchpad", {{"desktop", ref.desktop},
                                    {"name", ref.name},
                                    {"connector", connector},
                                    {"open", open},
                                    {"cause", cause}});
    };
    for (const auto &[connector, ref] : m_lastOpenScratchpads) {
        const auto it = now.find(connector);
        if (it == now.end() || it->second != ref)
            post(connector, ref, false);
    }
    for (const auto &[connector, ref] : now) {
        const auto it = m_lastOpenScratchpads.find(connector);
        if (it == m_lastOpenScratchpads.end() || it->second != ref)
            post(connector, ref, true);
    }
    m_lastOpenScratchpads = now;
}

void CVirtualDesktopManager::onSpecialWorkspaceChanged() {
    // Inside Hyprland's handler, and maybe one of several: compare once, on the next turn.
    if (m_pendingScratchpadPost != 0 || !m_hypr)
        return;
    m_pendingScratchpadPost = m_hypr->doLater([this] {
        m_pendingScratchpadPost = 0;
        postScratchpadChanges();
    });
}

std::optional<std::string> CVirtualDesktopManager::scratchpadOfPlace(const SPlace &place) const {
    if (!place.scratchpad || !scratchpadSpec(*place.scratchpad) || m_model.count() < 1)
        return std::nullopt;
    return scratchpadWorkspace(
        {std::clamp(place.desktop, 1, m_model.count()), *place.scratchpad});
}

} // namespace VDM
