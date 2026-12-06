/**
 * @file Sticky.cpp
 * @brief Sticky windows: how they follow, actions and moves (docs/design.md, Sticky windows).
 */

#include "core/Sticky.hpp"

namespace VDM {

eStickyHow stickyHow(bool floating, bool fullscreen) {
    // Hyprland pins only a floating window that is not fullscreen.
    return floating && !fullscreen ? eStickyHow::Pin : eStickyHow::Move;
}

bool applyStickyAction(std::string_view action, bool sticky) {
    if (action == "on")
        return true;
    if (action == "off")
        return false;
    return !sticky;
}

std::map<Scheme::WorkspaceId, Scheme::WorkspaceId>
switchChanges(const CDesktopModel &model, std::string_view group, int from, int to) {
    std::map<Scheme::WorkspaceId, Scheme::WorkspaceId> changes;
    if (from == to)
        return changes;
    for (const auto *slot : model.slotsOfGroup(group))
        if (slot->managed && !slot->isStatic)
            changes.emplace(model.workspaceId(from, *slot), model.workspaceId(to, *slot));
    return changes;
}

std::optional<std::pair<Scheme::WorkspaceId, Scheme::WorkspaceId>>
nativeChange(const CDesktopModel &model, Scheme::WorkspaceId left, Scheme::WorkspaceId shown) {
    const auto from = model.locate(left), to = model.locate(shown);
    if (!from || !to || from->lane != to->lane || left == shown)
        return std::nullopt;
    const auto *slot = model.slotForLane(from->lane);
    if (!slot || !slot->managed || slot->isStatic)
        return std::nullopt;
    return std::pair{left, shown};
}

std::vector<SStickyMove>
stickyMoves(const std::vector<SStickyWindow> &windows,
            const std::map<Scheme::WorkspaceId, Scheme::WorkspaceId> &changes) {
    std::vector<SStickyMove> moves;
    for (const auto &w : windows) {
        if (w.how != eStickyHow::Move || !w.workspace)
            continue;
        if (const auto it = changes.find(*w.workspace); it != changes.end())
            moves.push_back({w.address, it->second});
    }
    return moves;
}

} // namespace VDM
