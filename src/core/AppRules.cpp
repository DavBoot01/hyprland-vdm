#include "core/AppRules.hpp"

#include <algorithm>
#include <format>

namespace VDM {

std::vector<std::string> validateAppRule(const SAppRule &rule, const std::vector<SAppRule> &earlier,
                                         const std::vector<SOutputDecl> &outputs,
                                         const SDesktopsConfig &desktops) {
    std::vector<std::string> errors;
    if (std::ranges::any_of(earlier, [&](const auto &r) { return r.name == rule.name; }))
        errors.push_back(std::format("a rule named '{}' is already declared", rule.name));
    if (rule.match.empty())
        errors.push_back("field 'match': at least one property is needed");
    if (!rule.sticky && (rule.desktop < 1 || rule.desktop > desktops.maxDesktops()))
        errors.push_back(std::format("field 'desktop': no desktop {} (at most {}; declare "
                                     "vdm.desktops before the rules)",
                                     rule.desktop, desktops.maxDesktops()));
    switch (rule.target.kind) {
    case SAppTarget::eKind::Slot:
        if (rule.target.slot < 0 || rule.target.slot >= desktops.maxSlots)
            errors.push_back(std::format("field 'slot': {} is outside 0..{} (max_slots)",
                                         rule.target.slot, desktops.maxSlots - 1));
        break;
    case SAppTarget::eKind::Output:
        if (rule.target.name.find('-') == std::string::npos &&
            std::ranges::none_of(outputs, [&](const auto &o) { return o.name == rule.target.name; }))
            errors.push_back(std::format("field 'output': no output named '{}' (declare outputs "
                                         "with vdm.output before the rules, or give a connector)",
                                         rule.target.name));
        break;
    case SAppTarget::eKind::Group:
        if (rule.target.name.empty())
            errors.push_back("field 'group': must not be empty");
        break;
    case SAppTarget::eKind::Focused:
        break;
    }
    return errors;
}

std::optional<SPlacement>
resolvePlacement(int desktop, const SAppTarget &target, const CDesktopModel &model,
                 const std::vector<std::pair<std::string, std::string>> &declared,
                 const std::optional<std::string> &focused) {
    if (desktop < 1 || desktop > model.maxCount() || model.count() < 1)
        return std::nullopt;
    // A desktop that does not exist yet: the last one, until it does.
    const bool desktopFallback = desktop > model.count();
    if (desktopFallback)
        desktop = model.count();

    const auto usable = [](const SSlot *slot) { return slot && slot->managed ? slot : nullptr; };
    const SSlot *slot = nullptr;
    switch (target.kind) {
    case SAppTarget::eKind::Focused:
        slot = focused ? usable(model.slotForConnector(*focused)) : nullptr;
        if (!slot)
            return std::nullopt; // Hyprland decides
        break;
    case SAppTarget::eKind::Slot:
        slot = target.slot < model.config().maxSlots ? usable(model.slotForLane(target.slot))
                                                     : nullptr;
        break;
    case SAppTarget::eKind::Output: {
        std::string connector = target.name;
        for (const auto &[name, c] : declared)
            if (name == target.name)
                connector = c;
        slot = usable(model.slotForConnector(connector));
        break;
    }
    case SAppTarget::eKind::Group: {
        const auto slots = model.slotsOfGroup(target.name);
        slot = slots.empty() ? nullptr : slots.front();
        break;
    }
    }

    bool fallback = false;
    if (!slot) {
        const auto managed = model.managedSlots();
        if (managed.empty())
            return std::nullopt;
        const auto main = model.slotsOfGroup(MAIN_GROUP);
        slot = main.empty() ? managed.front() : main.front();
        fallback = true;
    }
    const int shown = slot->isStatic ? 1 : desktop;
    return SPlacement{model.workspaceId(shown, *slot), slot->connector, shown, fallback,
                      desktopFallback};
}

std::string describeTarget(const SAppTarget &target) {
    switch (target.kind) {
    case SAppTarget::eKind::Slot:
        return std::format("slot {}", target.slot);
    case SAppTarget::eKind::Output:
        return std::format("output {}", target.name);
    case SAppTarget::eKind::Group:
        return std::format("group {}", target.name);
    case SAppTarget::eKind::Focused:
        break;
    }
    return "focused output";
}

} // namespace VDM
