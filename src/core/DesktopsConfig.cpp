#include "core/DesktopsConfig.hpp"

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

    if (config.count < 1)
        error("count", "must be at least 1");
    if (config.stride <= config.count)
        error("stride", std::format("must be greater than count ({})", config.count));
    if (config.maxSlots < 1)
        error("max_slots", "must be at least 1");

    // Highest managed id: last desktop on the last slot lane. Hyprland ids are 32-bit.
    if (config.count >= 1 && config.stride > config.count && config.maxSlots >= 1) {
        const int64_t highest = Scheme::workspaceIdFor(
            config.count, static_cast<size_t>(config.maxSlots - 1), config.stride);
        if (highest > std::numeric_limits<int32_t>::max())
            error("max_slots",
                  std::format("workspace ids would exceed {} (stride {} × {} slots)",
                              std::numeric_limits<int32_t>::max(), config.stride, config.maxSlots));
    }

    std::set<std::string_view> seen;
    for (size_t i = 0; i < config.names.size() && i < static_cast<size_t>(config.count); ++i) {
        const auto &name = config.names[i];
        if (name.empty())
            error("names", std::format("entry {} is empty", i + 1));
        else if (!seen.insert(name).second)
            error("names", std::format("'{}' is used more than once", name));
    }

    if (config.nameTemplate.empty())
        error("name_template", "must not be empty");

    if (config.swipe) {
        if (config.swipe->fingers < 2)
            error("swipe.fingers", "must be at least 2");
        if (config.swipe->distance < 1)
            error("swipe.distance", "must be at least 1");
    }

    return errors;
}

} // namespace VDM
