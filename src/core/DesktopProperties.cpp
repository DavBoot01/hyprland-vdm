#include "core/DesktopProperties.hpp"

#include "core/JsonUtils.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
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

std::expected<SDesktopProperties, std::string> propertiesFromJson(std::string_view text) {
    using json = nlohmann::json;
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
        return std::unexpected(std::string("not a JSON object"));
    SDesktopProperties p;
    const auto wrong = [](std::string_view key, std::string_view what) {
        return std::unexpected(std::format("field '{}' must be {}", key, what));
    };
    for (const auto &[key, v] : j.items()) {
        if (key == "layout" || key == "wallpaper") {
            if (!v.is_string())
                return wrong(key, "a string");
            (key == "layout" ? p.layout : p.wallpaper) = v.get<std::string>();
        } else if (key == "layout_opts") {
            if (!v.is_object())
                return wrong(key, "an object");
            auto &opts = p.layoutOpts.emplace();
            for (const auto &[name, o] : v.items()) {
                if (o.is_string())
                    opts[name] = o.get<std::string>();
                else if (o.is_boolean() || o.is_number())
                    opts[name] = o.dump();
                else
                    return wrong("layout_opts." + name, "a string, boolean or number");
            }
        } else if (key == "gaps_in" || key == "gaps_out") {
            auto &field = key == "gaps_in" ? p.gapsIn : p.gapsOut;
            if (v.is_number_integer() && v.get<int>() >= 0) {
                const int g = v.get<int>();
                field = SGaps{g, g, g, g};
            } else if (v.is_string()) {
                const auto gaps = parseGaps(v.get<std::string>());
                if (!gaps)
                    return std::unexpected(std::format("field '{}': {}", key, gaps.error()));
                field = *gaps;
            } else if (v.is_array() && v.size() == 4 &&
                       std::ranges::all_of(v, [](const json &n) {
                           return n.is_number_integer() && n.get<int>() >= 0;
                       })) {
                field = SGaps{v[0].get<int>(), v[1].get<int>(), v[2].get<int>(), v[3].get<int>()};
            } else {
                return wrong(key, "a non-negative integer, a string or four integers");
            }
        } else if (key == "border_size") {
            if (!v.is_number_integer())
                return wrong(key, "an integer");
            p.borderSize = v.get<int>();
        } else if (key == "no_rounding" || key == "no_shadow" || key == "decorate") {
            if (!v.is_boolean())
                return wrong(key, "a boolean");
            (key == "no_rounding" ? p.noRounding : key == "no_shadow" ? p.noShadow : p.decorate) =
                v.get<bool>();
        } else {
            return std::unexpected(std::format("no property '{}'", key));
        }
    }
    return p;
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
