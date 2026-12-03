#include "core/MonitorConfig.hpp"

#include "core/WorkspaceScheme.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <format>
#include <limits>
#include <set>

namespace VDM {

namespace {

template <typename T>
bool parseNumber(std::string_view text, T &out) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc() && end == text.data() + text.size();
}

/** @brief Lane problems of one output given the desktop settings. */
void checkLane(const SOutputDecl &output, const SDesktopsConfig &desktops,
               std::vector<std::string> &errors) {
    if (!output.lane)
        return;
    const int lane = *output.lane;
    if (lane < desktops.maxSlots)
        errors.push_back(std::format("output '{}': lane {} is reserved for slots (lanes 0..{}, "
                                     "max_slots = {}); use {} or more",
                                     output.name, lane, desktops.maxSlots - 1, desktops.maxSlots,
                                     desktops.maxSlots));
    const auto highest = Scheme::workspaceIdFor(
        desktops.maxDesktops(), static_cast<size_t>(std::max(0, lane)), desktops.stride);
    if (highest > std::numeric_limits<int32_t>::max())
        errors.push_back(std::format("output '{}': lane {} gives workspace ids above {}",
                                     output.name, lane, std::numeric_limits<int32_t>::max()));
}

} // namespace

bool isValidMode(std::string_view mode) {
    if (mode == "preferred" || mode == "highres" || mode == "highrr")
        return true;
    const auto at = mode.find('@');
    const auto size = mode.substr(0, at);
    const auto x = size.find('x');
    if (x == std::string_view::npos)
        return false;
    int w = 0, h = 0;
    if (!parseNumber(size.substr(0, x), w) || !parseNumber(size.substr(x + 1), h) || w <= 0 ||
        h <= 0)
        return false;
    if (at == std::string_view::npos)
        return true;
    double rate = 0;
    return parseNumber(mode.substr(at + 1), rate) && rate > 0;
}

std::optional<SPosition> parsePosition(std::string_view text) {
    const auto x = text.find('x');
    if (x == std::string_view::npos)
        return std::nullopt;
    SPosition p;
    if (!parseNumber(text.substr(0, x), p.x) || !parseNumber(text.substr(x + 1), p.y))
        return std::nullopt;
    return p;
}

std::vector<std::string> validateOutput(const SOutputDecl &output,
                                        const std::vector<SOutputDecl> &earlier,
                                        const SDesktopsConfig &desktops) {
    std::vector<std::string> errors;
    if (std::ranges::any_of(earlier, [&](const auto &o) { return o.name == output.name; }))
        errors.push_back(std::format("an output named '{}' is already declared", output.name));
    if (output.usesEdid() && output.connector)
        errors.push_back("give either EDID fields (make, model, serial) or connector, not both");
    if (!output.usesEdid() && !output.connector)
        errors.push_back("a selector is needed: make, model, serial or connector");
    if (!isValidMode(output.mode))
        errors.push_back(std::format("field 'mode': '{}' is not WxH, WxH@R, preferred, highres "
                                     "or highrr",
                                     output.mode));
    if (output.scale < 0)
        errors.push_back("field 'scale': must be positive or \"auto\"");
    if (output.transform < 0 || output.transform > 7)
        errors.push_back("field 'transform': must be between 0 and 7");
    if (output.lid)
        if (const auto other = std::ranges::find_if(earlier, &SOutputDecl::lid);
            other != earlier.end())
            errors.push_back(std::format("field 'lid': only one output can have a lid ('{}' has it)",
                                         other->name));

    const auto binding = output.binding.value_or(desktops.binding);
    if (binding == eBinding::Output && !output.lane)
        errors.push_back("field 'lane' is required with binding = \"output\"");
    if (binding == eBinding::Slot && output.lane)
        errors.push_back("field 'lane' only applies with binding = \"output\"");
    if (binding == eBinding::Output) {
        checkLane(output, desktops, errors);
        for (const auto &o : earlier)
            if (o.lane && output.lane && *o.lane == *output.lane)
                errors.push_back(
                    std::format("lane {} is already used by output '{}'", *output.lane, o.name));
    }
    return errors;
}

std::vector<std::string> validateLanes(const std::vector<SOutputDecl> &outputs,
                                       const SDesktopsConfig &desktops) {
    std::vector<std::string> errors;
    for (const auto &output : outputs)
        checkLane(output, desktops, errors);
    return errors;
}

std::vector<std::string> validateProfile(const SProfileDecl &profile,
                                         const std::vector<SOutputDecl> &outputs,
                                         const std::vector<SProfileDecl> &earlier) {
    std::vector<std::string> errors;
    if (std::ranges::any_of(earlier, [&](const auto &p) { return p.name == profile.name; }))
        errors.push_back(std::format("a profile named '{}' is already declared", profile.name));
    if (profile.outputs.empty())
        errors.push_back("field 'outputs': at least one entry is needed");

    std::set<std::string> seen;
    bool anyEnabled = false;
    for (const auto &entry : profile.outputs) {
        if (!std::ranges::any_of(outputs, [&](const auto &o) { return o.name == entry.output; }))
            errors.push_back(std::format("output '{}' is not declared (declare outputs with "
                                         "vdm.output before the profiles that use them)",
                                         entry.output));
        if (!seen.insert(entry.output).second)
            errors.push_back(std::format("output '{}' is listed twice", entry.output));
        if (!entry.disabled)
            anyEnabled = true;
        if (entry.mode && !isValidMode(*entry.mode))
            errors.push_back(
                std::format("output '{}': mode '{}' is not valid", entry.output, *entry.mode));
        if (entry.transform && (*entry.transform < 0 || *entry.transform > 7))
            errors.push_back(
                std::format("output '{}': transform must be between 0 and 7", entry.output));
        if (entry.disabled && entry.mirrorOf)
            errors.push_back(
                std::format("output '{}': a disabled output cannot mirror", entry.output));
    }
    if (!profile.outputs.empty() && !anyEnabled)
        errors.push_back("at least one output must be enabled");

    // mirror_of must name another enabled output of this profile.
    const auto enabledInProfile = [&](const std::string &name) {
        return std::ranges::any_of(profile.outputs, [&](const auto &e) {
            return e.output == name && !e.disabled && !e.mirrorOf;
        });
    };
    for (const auto &entry : profile.outputs) {
        if (!entry.mirrorOf)
            continue;
        if (*entry.mirrorOf == entry.output)
            errors.push_back(std::format("output '{}' cannot mirror itself", entry.output));
        else if (!enabledInProfile(*entry.mirrorOf))
            errors.push_back(std::format("output '{}': mirror_of '{}' must be an enabled output "
                                         "of this profile that is not itself a mirror",
                                         entry.output, *entry.mirrorOf));
    }
    if (profile.extra && profile.extra->action == "mirror") {
        if (!profile.extra->mirrorOf)
            errors.push_back("field 'extra': action \"mirror\" needs mirror_of");
        else if (!enabledInProfile(*profile.extra->mirrorOf))
            errors.push_back(std::format("field 'extra': mirror_of '{}' must be an enabled "
                                         "output of this profile",
                                         *profile.extra->mirrorOf));
    }
    return errors;
}

} // namespace VDM
