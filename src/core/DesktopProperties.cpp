#include "core/DesktopProperties.hpp"

#include "core/JsonUtils.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <ranges>

namespace VDM {

std::expected<SGaps, std::string> parseGaps(std::string_view text) {
    std::vector<int> values;
    for (const auto part : text | std::views::split(' ')) {
        const std::string_view word(part.begin(), part.end());
        if (word.empty())
            continue;
        int value = 0;
        const auto [end, ec] = std::from_chars(word.data(), word.data() + word.size(), value);
        if (ec != std::errc{} || end != word.data() + word.size())
            return std::unexpected(std::format("'{}' is not an integer", word));
        if (value < 0)
            return std::unexpected(std::format("{} is negative", value));
        values.push_back(value);
    }
    switch (values.size()) {
    case 1:
        return SGaps{values[0], values[0], values[0], values[0]};
    case 2:
        return SGaps{values[0], values[1], values[0], values[1]};
    case 3:
        return SGaps{values[0], values[1], values[2], values[1]};
    case 4:
        return SGaps{values[0], values[1], values[2], values[3]};
    default:
        return std::unexpected(std::string("expected one to four integers"));
    }
}

std::string gapsText(const SGaps &gaps) {
    if (gaps.top == gaps.right && gaps.right == gaps.bottom && gaps.bottom == gaps.left)
        return std::to_string(gaps.top);
    return std::format("{} {} {} {}", gaps.top, gaps.right, gaps.bottom, gaps.left);
}

const std::vector<std::string> &SDesktopProperties::fieldNames() {
    static const std::vector<std::string> names{"layout",      "layout_opts", "gaps_in",
                                                "gaps_out",    "border_size", "no_rounding",
                                                "no_shadow",   "decorate",    "wallpaper"};
    return names;
}

void SDesktopProperties::overlay(const SDesktopProperties &over) {
    const auto take = [](auto &mine, const auto &theirs) {
        if (theirs)
            mine = theirs;
    };
    take(layout, over.layout);
    take(layoutOpts, over.layoutOpts);
    take(gapsIn, over.gapsIn);
    take(gapsOut, over.gapsOut);
    take(borderSize, over.borderSize);
    take(noRounding, over.noRounding);
    take(noShadow, over.noShadow);
    take(decorate, over.decorate);
    take(wallpaper, over.wallpaper);
}

bool SDesktopProperties::reset(const std::vector<std::string> &fields) {
    for (const auto &field : fields)
        if (!std::ranges::contains(fieldNames(), field))
            return false;
    const auto named = [&](std::string_view field) { return std::ranges::contains(fields, field); };
    if (named("layout"))
        layout.reset();
    if (named("layout_opts"))
        layoutOpts.reset();
    if (named("gaps_in"))
        gapsIn.reset();
    if (named("gaps_out"))
        gapsOut.reset();
    if (named("border_size"))
        borderSize.reset();
    if (named("no_rounding"))
        noRounding.reset();
    if (named("no_shadow"))
        noShadow.reset();
    if (named("decorate"))
        decorate.reset();
    if (named("wallpaper"))
        wallpaper.reset();
    return true;
}

std::vector<std::string> SDesktopProperties::setFields() const {
    const bool set[] = {layout.has_value(),     layoutOpts.has_value(), gapsIn.has_value(),
                        gapsOut.has_value(),    borderSize.has_value(), noRounding.has_value(),
                        noShadow.has_value(),   decorate.has_value(),   wallpaper.has_value()};
    std::vector<std::string> out;
    for (size_t i = 0; i < fieldNames().size(); ++i)
        if (set[i])
            out.push_back(fieldNames()[i]);
    return out;
}

std::vector<std::string> validate(const SDesktopProperties &properties) {
    std::vector<std::string> errors;
    const auto error = [&](std::string_view field, std::string_view message) {
        errors.push_back(std::format("field '{}': {}", field, message));
    };
    if (properties.layout && properties.layout->empty())
        error("layout", "must not be empty");
    if (properties.layoutOpts)
        for (const auto &[name, value] : *properties.layoutOpts)
            if (name.empty())
                error("layout_opts", "option names must not be empty");
    if (properties.borderSize && *properties.borderSize < 0)
        error("border_size", "must not be negative");
    if (properties.wallpaper && properties.wallpaper->empty())
        error("wallpaper", "must not be empty");
    return errors;
}

std::string expandHome(std::string_view path, std::string_view home) {
    if (home.empty())
        return std::string(path);
    if (path == "~")
        return std::string(home);
    if (path.starts_with("~/"))
        return std::format("{}{}", home, path.substr(1));
    return std::string(path);
}

std::string propertiesJson(const SDesktopProperties &properties) {
    std::vector<std::string> fields;
    const auto add = [&](std::string_view name, const std::string &value) {
        fields.push_back(std::format("\"{}\":{}", name, value));
    };
    const auto quoted = [](std::string_view text) {
        return std::format("\"{}\"", Json::escape(text));
    };
    const auto gaps = [](const SGaps &g) {
        return std::format("[{},{},{},{}]", g.top, g.right, g.bottom, g.left);
    };
    if (properties.layout)
        add("layout", quoted(*properties.layout));
    if (properties.layoutOpts) {
        std::vector<std::string> opts;
        for (const auto &[name, value] : *properties.layoutOpts)
            opts.push_back(std::format("{}:{}", quoted(name), quoted(value)));
        std::string joined;
        for (const auto &o : opts)
            joined += (joined.empty() ? "" : ",") + o;
        add("layout_opts", "{" + joined + "}");
    }
    if (properties.gapsIn)
        add("gaps_in", gaps(*properties.gapsIn));
    if (properties.gapsOut)
        add("gaps_out", gaps(*properties.gapsOut));
    if (properties.borderSize)
        add("border_size", std::to_string(*properties.borderSize));
    if (properties.noRounding)
        add("no_rounding", *properties.noRounding ? "true" : "false");
    if (properties.noShadow)
        add("no_shadow", *properties.noShadow ? "true" : "false");
    if (properties.decorate)
        add("decorate", *properties.decorate ? "true" : "false");
    if (properties.wallpaper)
        add("wallpaper", quoted(*properties.wallpaper));
    std::string out = "{";
    for (size_t i = 0; i < fields.size(); ++i)
        out += (i ? "," : "") + fields[i];
    return out + "}";
}

SDesktopProperties resolveProperties(const SDesktopProperties &defaults,
                                     const SDesktopProperties *configured,
                                     const SRuntimeProperties *runtime) {
    SDesktopProperties out = defaults;
    if (configured && !(runtime && runtime->replacesConfigured))
        out.overlay(*configured);
    if (runtime)
        out.overlay(runtime->properties);
    return out;
}

} // namespace VDM
