#pragma once

/**
 * @file DesktopProperties.hpp
 * @brief What a desktop can have of its own: layout, gaps, border, decorations, wallpaper
 *        (docs/design.md, Desktop properties). Pure, unit-tested.
 */

#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VDM {

/** @brief Gaps as Hyprland takes them: top, right, bottom, left, in pixels. */
struct SGaps {
    int top = 0, right = 0, bottom = 0, left = 0;

    bool operator==(const SGaps &) const = default;
};

/**
 * @brief Gaps from one to four non-negative integers separated by spaces, as CSS margins:
 *        "5" (all), "5 10" (vertical horizontal), "5 10 15" (top horizontal bottom),
 *        "5 10 15 20" (top right bottom left).
 */
std::expected<SGaps, std::string> parseGaps(std::string_view text);

/** @brief The shortest text parseGaps reads back as @p gaps ("5", or "5 10 15 20"). */
std::string gapsText(const SGaps &gaps);

/** @brief The properties of a desktop, or a layer of them: every field may be unset. */
struct SDesktopProperties {
    std::optional<std::string> layout;
    /// Layout options by name, values as Hyprland keeps them (strings). One field: set or
    /// reset as a whole.
    std::optional<std::map<std::string, std::string>> layoutOpts;
    std::optional<SGaps> gapsIn;
    std::optional<SGaps> gapsOut;
    std::optional<int> borderSize;
    std::optional<bool> noRounding;
    std::optional<bool> noShadow;
    std::optional<bool> decorate;
    std::optional<std::string> wallpaper;

    bool operator==(const SDesktopProperties &) const = default;

    /** @brief No field is set. */
    bool empty() const { return *this == SDesktopProperties{}; }

    /** @brief The fields set in @p over replace ours; the others stay. */
    void overlay(const SDesktopProperties &over);

    /** @brief Unsets the fields named (Lua names, see fieldNames()); false if one is unknown. */
    bool reset(const std::vector<std::string> &fields);

    /** @brief The Lua names of the fields that are set, in fieldNames() order. */
    std::vector<std::string> setFields() const;

    /** @brief Every field's Lua name: layout, layout_opts, gaps_in, … wallpaper. */
    static const std::vector<std::string> &fieldNames();
};

/**
 * @brief Checks the values of a layer: a non-empty layout and wallpaper, non-negative border
 *        and gaps, layout option names not empty.
 * @return One message per problem, each starting with "field '<lua name>': ".
 */
std::vector<std::string> validate(const SDesktopProperties &properties);

/** @brief @p path with a leading "~/" (or "~" alone) replaced by @p home; otherwise as it is. */
std::string expandHome(std::string_view path, std::string_view home);

/** @brief The JSON object of the fields that are set (gaps as [top, right, bottom, left]). */
std::string propertiesJson(const SDesktopProperties &properties);

/**
 * @brief Reads a JSON object of properties, as propertiesJson writes it and as vdctl takes
 *        it: gaps as a non-negative integer, a string ("0 8") or [top, right, bottom, left];
 *        layout_opts values strings, booleans or numbers. Unknown fields are errors.
 * @return The properties, or a message ("field 'gaps_in': …").
 */
std::expected<SDesktopProperties, std::string> propertiesFromJson(std::string_view text);

/** @brief A desktop's properties set at runtime, and whether they hide the configured ones. */
struct SRuntimeProperties {
    SDesktopProperties properties;
    /// The desktop got another number (a desktop before it was destroyed): what is configured
    /// for its new number is not its own, so only the defaults are under @c properties.
    bool replacesConfigured = false;

    bool operator==(const SRuntimeProperties &) const = default;
};

/**
 * @brief A desktop's properties: @p runtime over the configured ones (unless it replaces
 *        them) over @p defaults, field by field.
 */
SDesktopProperties resolveProperties(const SDesktopProperties &defaults,
                                     const SDesktopProperties *configured,
                                     const SRuntimeProperties *runtime);

} // namespace VDM
