#include "core/Homes.hpp"

#include <algorithm>

namespace VDM {

void CHomeBook::record(const std::string &address, SHome home) {
    if (const auto it = m_homes.find(address); it != m_homes.end()) {
        it->second.lane = home.lane;
        return;
    }
    m_homes.emplace(address, std::move(home));
}

const SHome *CHomeBook::find(std::string_view address) const {
    const auto it = m_homes.find(address);
    return it == m_homes.end() ? nullptr : &it->second;
}

void CHomeBook::forget(std::string_view address) {
    if (const auto it = m_homes.find(address); it != m_homes.end())
        m_homes.erase(it);
}

void CHomeBook::moved(std::string_view address, std::optional<int> lane) {
    const auto it = m_homes.find(address);
    if (it != m_homes.end() && (!lane || *lane != it->second.lane))
        m_homes.erase(it);
}

SRestorePlan planRestore(const CHomeBook &book, const CDesktopModel &model,
                         const std::vector<SSlotIdentity> &slots,
                         const std::vector<std::pair<std::string, Scheme::WorkspaceId>> &windows) {
    SRestorePlan plan;
    for (const auto &[address, workspace] : windows) {
        const auto *home = book.find(address);
        if (!home)
            continue;
        const auto target = std::ranges::find(slots, home->identity, &SSlotIdentity::identity);
        if (target == slots.end() || !target->slot || !target->slot->managed)
            continue;
        const auto location = model.locate(workspace);
        if (!location) {
            plan.dropped.push_back(address);
            continue;
        }
        if (location->lane == target->slot->lane) {
            plan.dropped.push_back(address);
            continue;
        }
        plan.moves.push_back({.address = address,
                              .workspace = model.workspaceId(location->desktop, *target->slot),
                              .connector = target->slot->connector,
                              .home = *home});
    }
    return plan;
}

} // namespace VDM
