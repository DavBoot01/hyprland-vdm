#include "core/DesktopsConfig.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <set>

namespace VDM {

std::vector<std::string> validate(const SDesktopsConfig &config) {
    std::vector<std::string> errors;
    const auto error = [&](std::string_view field, std::string_view message) {
        errors.push_back(std::format("field '{}': {}", field, message));
    };

    if (config.variable()) {
        if (config.countGiven)
            error("count", "cannot be combined with min, max or dynamic");
        if (config.min && *config.min < 1)
            error("min", "must be at least 1");
        if (config.max && *config.max >= config.stride)
            error("max", std::format("must be less than stride ({})", config.stride));
        if (config.max && *config.max < 1)
            error("max", "must be at least 1");
        if (config.minDesktops() > config.maxDesktops())
            error("min", std::format("must not be greater than max ({})", config.maxDesktops()));
        if (config.dynamic) {
            if (!config.max)
                error("max", "required with dynamic");
            else if (config.minDesktops() == config.maxDesktops())
                error("dynamic", "needs min < max: there would be nothing to add or remove");
            if (config.dynamic->spare < 1)
                error("dynamic.spare", "must be at least 1");
            if (config.dynamic->shrinkDelayMs < 0)
                error("dynamic.shrink_delay_ms", "must not be negative");
        }
        if (config.stride < 2)
            error("stride", "must be at least 2");
    } else {
        if (config.count < 1)
            error("count", "must be at least 1");
        if (config.stride <= config.count)
            error("stride", std::format("must be greater than count ({})", config.count));
    }
    if (config.maxSlots < 1)
        error("max_slots", "must be at least 1");

    // Highest managed id: last desktop on the last slot lane. Hyprland ids are 32-bit.
    const int last = config.maxDesktops();
    if (last >= 1 && config.stride > last && config.maxSlots >= 1) {
        const int64_t highest =
            Scheme::workspaceIdFor(last, static_cast<size_t>(config.maxSlots - 1), config.stride);
        if (highest > std::numeric_limits<int32_t>::max())
            error("max_slots",
                  std::format("workspace ids would exceed {} (stride {} × {} slots)",
                              std::numeric_limits<int32_t>::max(), config.stride, config.maxSlots));
    }

    std::set<std::string_view> seen;
    for (size_t i = 0; i < config.names.size() && i < static_cast<size_t>(std::max(last, 0)); ++i) {
        const auto &name = config.names[i];
        if (name.empty())
            error("names", std::format("entry {} is empty", i + 1));
        else if (!seen.insert(name).second)
            error("names", std::format("'{}' is used more than once", name));
    }

    if (config.nameTemplate.empty())
        error("name_template", "must not be empty");

    for (auto &message : validate(config.properties))
        errors.push_back(std::move(message));
    for (const auto &[desktop, properties] : config.desktops) {
        if (desktop < 1 || desktop > last)
            errors.push_back(std::format("vdm.desktop({}): the desktop must be between 1 and {}",
                                         desktop, std::max(last, 1)));
        for (const auto &message : validate(properties))
            errors.push_back(std::format("vdm.desktop({}): {}", desktop, message));
    }

    if (config.swipe) {
        if (config.swipe->fingers < 2)
            error("swipe.fingers", "must be at least 2");
        if (config.swipe->distance < 1)
            error("swipe.distance", "must be at least 1");
    }

    return errors;
}

} // namespace VDM
