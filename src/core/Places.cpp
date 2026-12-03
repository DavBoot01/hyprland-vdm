#include "core/Places.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace VDM {

std::optional<SPlace> CPlaceBook::take(std::string_view appClass, std::string_view initialTitle) {
    auto it = std::ranges::find_if(m_pending, [&](const SPlace &p) {
        return p.appClass == appClass && p.initialTitle == initialTitle;
    });
    if (it == m_pending.end())
        it = std::ranges::find_if(m_pending, [&](const SPlace &p) { return p.appClass == appClass; });
    if (it == m_pending.end())
        return std::nullopt;
    auto place = std::move(*it);
    m_pending.erase(it);
    return place;
}

std::vector<SPlaceRule> CPlaceBook::rules() const {
    std::vector<SPlaceRule> out;
    std::set<std::string, std::less<>> classes;
    for (const auto &p : m_pending)
        if (classes.insert(p.appClass).second)
            out.push_back({p.appClass, std::nullopt, p});
    std::set<std::pair<std::string, std::string>> titled;
    for (const auto &p : m_pending)
        if (!p.initialTitle.empty() && titled.emplace(p.appClass, p.initialTitle).second)
            out.push_back({p.appClass, p.initialTitle, p});
    return out;
}

std::optional<SPlaceTarget> resolvePlace(const SPlace &place, const CDesktopModel &model,
                                         const std::vector<SSlotIdentity> &slots) {
    const SSlot *slot = nullptr;
    for (const auto &s : slots)
        if (s.slot && s.slot->managed && s.identity == place.identity)
            slot = s.slot;
    bool away = false;
    if (!slot) {
        away = true;
        const auto main = model.slotsOfGroup("main");
        if (!main.empty())
            slot = main.front();
        else if (const auto managed = model.managedSlots(); !managed.empty())
            slot = managed.front();
    }
    if (!slot)
        return std::nullopt;
    const int desktop = slot->isStatic ? 1 : std::clamp(place.desktop, 1, std::max(model.count(), 1));
    return SPlaceTarget{model.workspaceId(desktop, *slot), slot->connector, slot->lane, away};
}

std::string exactRegex(std::string_view text) {
    std::string out = "^";
    for (const char c : text) {
        if (std::string_view("\\.^$|?*+()[]{}").find(c) != std::string_view::npos)
            out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('$');
    return out;
}

} // namespace VDM
